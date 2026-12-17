// SPDX-License-Identifier: GPL-2.0-only
/*
 * Read-only diagnostic probe for MediaTek MT6855 LK CCCI tag memory and CCIF.
 *
 * Binds "mediatek,mddriver", validates ccci,modem_info_v2 against
 * /reserved-memory/mblock-25-ccci_tag_mem, maps the tag buffer read-only via
 * memremap(), parses allowlisted layout/version tags (skipping any sensitive
 * modem/calibration fields), and reads AP_CCIF0 status/busy registers without
 * issuing any register writes, IRQ requests, clock/regulator changes, or MD1
 * power transitions.
 */

#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/unaligned.h>

#define CCCI_LK_INFO_SIZE		48
#define CCCI_LK_INFO_VER_V3		3
#define CCCI_TAG_NAME_LEN		64
#define CCCI_TAG_HDR_SIZE		0x4c	/* 64 B name + 3 x u32 */
#define CCCI_TAG_MAX_COUNT		128
#define CCCI_TAG_MEM_MAX_SIZE		(1024 * 1024)

#define CCCI_MD_MEM_BLK_SIZE		24
#define CCCI_MD_MEM_MAX_BLKS		16
#define CCCI_SMEM_REGION_SIZE		40
#define CCCI_SMEM_MAX_REGIONS		64
#define CCCI_CACHE_INFO_MAX_WORDS	6
#define CCCI_CACHE_LAYOUT_MAX_WORDS	40
#define CCCI_CCB_INFO_MAX_WORDS		4
#define CCCI_ERR_TRACE_SNIPPET_LEN	160

/* AP_CCIF0 read-only register offsets (compatible "mediatek,ccci_ccif") */
#define CCIF_CON			0x000
#define CCIF_BUSY			0x004
#define CCIF_START			0x008
#define CCIF_RCHNUM			0x010
#define CCIF_IRQ0_MASK			0x018
#define CCIF_IRQ1_MASK			0x01c
#define CCIF_SRAM_BASE			0x100
#define CCIF_SRAM_PROBE_WORDS		8

struct mtk_ccci_lk_info {
	u64 tag_mem_base;
	u64 tag_mem_size;
	u32 version;
	u32 tag_num;
	u32 md_enable_bitmap;
};

struct mtk_ccci_md_mem_blk {
	u32 words[CCCI_MD_MEM_BLK_SIZE / 4];
	u64 ap_phy_addr;
};

struct mtk_ccci_smem_region {
	u64 ap_phy_addr;
	u32 words[CCCI_SMEM_REGION_SIZE / 4];
};

struct mtk_ccci_parsed_tags {
	u32 parsed_count;

	bool has_md_platform;
	char md_platform[CCCI_TAG_NAME_LEN];

	bool has_md_build_ver;
	char md_build_ver[CCCI_TAG_NAME_LEN];

	bool has_md_bank0_base;
	u64 md_bank0_base;

	bool has_md_mem_layout;
	u32 md_mem_blk_count;
	u32 md_mem_layout_bytes;
	struct mtk_ccci_md_mem_blk md_mem_blks[CCCI_MD_MEM_MAX_BLKS];

	bool has_nc_smem_num;
	u32 nc_smem_num;
	bool has_nc_smem_layout;
	u32 nc_smem_count;
	u32 nc_smem_layout_bytes;
	struct mtk_ccci_smem_region nc_smem[CCCI_SMEM_MAX_REGIONS];

	bool has_c_smem_num;
	u32 c_smem_num;
	bool has_c_smem_layout;
	u32 c_smem_count;
	u32 c_smem_layout_bytes;
	struct mtk_ccci_smem_region c_smem[CCCI_SMEM_MAX_REGIONS];

	bool has_cache_info;
	u32 cache_info_bytes;
	u32 cache_info_words[CCCI_CACHE_INFO_MAX_WORDS];

	bool has_cache_layout;
	u32 cache_layout_bytes;
	u32 cache_layout_words[CCCI_CACHE_LAYOUT_MAX_WORDS];

	bool has_cache_offset;
	u32 cache_offset;

	bool has_ccb_info;
	u32 ccb_info_bytes;
	u32 ccb_info_words[CCCI_CCB_INFO_MAX_WORDS];

	bool has_err_trace;
	u32 err_trace_size;
	char err_trace_snippet[CCCI_ERR_TRACE_SNIPPET_LEN];
};

static int mtk_ccci_parse_lk_info(const u8 *prop, size_t prop_len,
				  struct mtk_ccci_lk_info *info)
{
	if (!prop || !info || prop_len < CCCI_LK_INFO_SIZE)
		return -EINVAL;

	info->tag_mem_base = get_unaligned_le64(prop + 0x00);
	info->tag_mem_size = get_unaligned_le64(prop + 0x08);
	info->version = get_unaligned_le32(prop + 0x10);
	info->tag_num = get_unaligned_le32(prop + 0x14);
	info->md_enable_bitmap = get_unaligned_le32(prop + 0x18);

	return 0;
}

static int mtk_ccci_validate_tag_span(u64 base, u64 size,
				      u64 mblock_base, u64 mblock_size)
{
	if (!base || !size || size > CCCI_TAG_MEM_MAX_SIZE)
		return -EINVAL;

	if (base < mblock_base || size > mblock_size)
		return -ERANGE;

	if (base - mblock_base > mblock_size - size)
		return -ERANGE;

	return 0;
}

static void mtk_ccci_copy_ascii(char *dst, size_t dst_len,
				const u8 *src, size_t src_len)
{
	size_t i;
	size_t limit;

	if (!dst || !dst_len)
		return;

	limit = dst_len - 1;
	if (src_len < limit)
		limit = src_len;

	for (i = 0; i < limit; i++) {
		u8 ch = src[i];

		if (ch == '\0')
			break;
		dst[i] = (ch >= 0x20 && ch <= 0x7e) ? (char)ch : '.';
	}
	dst[i] = '\0';
}

static void mtk_ccci_parse_u32_words(const u8 *payload, u32 payload_sz,
				     u32 *words, u32 max_words)
{
	u32 count = payload_sz / 4;
	u32 i;

	if (count > max_words)
		count = max_words;

	for (i = 0; i < count; i++)
		words[i] = get_unaligned_le32(payload + i * 4);
}

static void mtk_ccci_parse_smem_array(const u8 *payload, u32 payload_sz,
				      struct mtk_ccci_smem_region *regions,
				      u32 *out_count)
{
	u32 count = payload_sz / CCCI_SMEM_REGION_SIZE;
	u32 i, j;

	if (count > CCCI_SMEM_MAX_REGIONS)
		count = CCCI_SMEM_MAX_REGIONS;

	for (i = 0; i < count; i++) {
		const u8 *entry = payload + (size_t)i * CCCI_SMEM_REGION_SIZE;

		regions[i].ap_phy_addr = get_unaligned_le64(entry);
		for (j = 0; j < CCCI_SMEM_REGION_SIZE / 4; j++)
			regions[i].words[j] = get_unaligned_le32(entry + j * 4);
	}
	*out_count = count;
}

static int mtk_ccci_parse_tags(const u8 *buf, size_t buf_size,
			       u32 expected_tag_num,
			       struct mtk_ccci_parsed_tags *out)
{
	u32 off = 0;
	u32 idx;

	if (!buf || !out || buf_size < CCCI_TAG_HDR_SIZE)
		return -EINVAL;

	if (!expected_tag_num || expected_tag_num > CCCI_TAG_MAX_COUNT)
		return -EINVAL;

	memset(out, 0, sizeof(*out));

	for (idx = 0; idx < expected_tag_num; idx++) {
		char name[CCCI_TAG_NAME_LEN];
		const u8 *hdr;
		const u8 *payload;
		u32 data_off;
		u32 data_sz;
		u32 next_off;
		u32 i, j;

		if (off > buf_size || buf_size - off < CCCI_TAG_HDR_SIZE)
			return -EINVAL;

		hdr = buf + off;
		mtk_ccci_copy_ascii(name, sizeof(name), hdr, CCCI_TAG_NAME_LEN);

		data_off = get_unaligned_le32(hdr + CCCI_TAG_NAME_LEN + 0);
		data_sz = get_unaligned_le32(hdr + CCCI_TAG_NAME_LEN + 4);
		next_off = get_unaligned_le32(hdr + CCCI_TAG_NAME_LEN + 8);

		if (data_off < off + CCCI_TAG_HDR_SIZE || data_off > buf_size)
			return -EINVAL;

		if (data_sz > buf_size - data_off)
			return -EINVAL;

		if (next_off <= off || next_off > buf_size)
			return -EINVAL;

		if (data_off > next_off || data_sz > next_off - data_off)
			return -EINVAL;

		payload = buf + data_off;

		if (strcmp(name, "md_platform") == 0) {
			out->has_md_platform = true;
			mtk_ccci_copy_ascii(out->md_platform,
					    sizeof(out->md_platform),
					    payload, data_sz);
		} else if (strcmp(name, "md_build_ver") == 0) {
			out->has_md_build_ver = true;
			mtk_ccci_copy_ascii(out->md_build_ver,
					    sizeof(out->md_build_ver),
					    payload, data_sz);
		} else if (strcmp(name, "md_bank0_base") == 0) {
			if (data_sz == 8) {
				out->has_md_bank0_base = true;
				out->md_bank0_base = get_unaligned_le64(payload);
			} else if (data_sz == 4) {
				out->has_md_bank0_base = true;
				out->md_bank0_base = get_unaligned_le32(payload);
			}
		} else if (strcmp(name, "md_mem_layout") == 0) {
			u32 count = data_sz / CCCI_MD_MEM_BLK_SIZE;

			if (count > CCCI_MD_MEM_MAX_BLKS)
				count = CCCI_MD_MEM_MAX_BLKS;

			out->has_md_mem_layout = true;
			out->md_mem_layout_bytes = data_sz;
			out->md_mem_blk_count = count;
			for (i = 0; i < count; i++) {
				const u8 *blk = payload +
						(size_t)i * CCCI_MD_MEM_BLK_SIZE;

				for (j = 0; j < CCCI_MD_MEM_BLK_SIZE / 4; j++)
					out->md_mem_blks[i].words[j] =
						get_unaligned_le32(blk + j * 4);
				out->md_mem_blks[i].ap_phy_addr =
					get_unaligned_le64(blk + 0x10);
			}
		} else if (strcmp(name, "nc_smem_layout_num") == 0) {
			if (data_sz >= 4) {
				out->has_nc_smem_num = true;
				out->nc_smem_num = get_unaligned_le32(payload);
			}
		} else if (strcmp(name, "nc_smem_layout") == 0) {
			out->has_nc_smem_layout = true;
			out->nc_smem_layout_bytes = data_sz;
			mtk_ccci_parse_smem_array(payload, data_sz,
						  out->nc_smem,
						  &out->nc_smem_count);
		} else if (strcmp(name, "c_smem_layout_num") == 0) {
			if (data_sz >= 4) {
				out->has_c_smem_num = true;
				out->c_smem_num = get_unaligned_le32(payload);
			}
		} else if (strcmp(name, "c_smem_layout") == 0) {
			out->has_c_smem_layout = true;
			out->c_smem_layout_bytes = data_sz;
			mtk_ccci_parse_smem_array(payload, data_sz,
						  out->c_smem,
						  &out->c_smem_count);
		} else if (strcmp(name, "md1_bank4_cache_info") == 0) {
			out->has_cache_info = true;
			out->cache_info_bytes = data_sz;
			mtk_ccci_parse_u32_words(payload, data_sz,
						 out->cache_info_words,
						 CCCI_CACHE_INFO_MAX_WORDS);
		} else if (strcmp(name, "md1_bank4_cache_layout") == 0) {
			out->has_cache_layout = true;
			out->cache_layout_bytes = data_sz;
			mtk_ccci_parse_u32_words(payload, data_sz,
						 out->cache_layout_words,
						 CCCI_CACHE_LAYOUT_MAX_WORDS);
		} else if (strcmp(name, "md1_smem_cahce_offset") == 0 ||
			   strcmp(name, "md1_smem_cache_offset") == 0) {
			if (data_sz >= 4) {
				out->has_cache_offset = true;
				out->cache_offset = get_unaligned_le32(payload);
			}
		} else if (strcmp(name, "ccb_info") == 0) {
			out->has_ccb_info = true;
			out->ccb_info_bytes = data_sz;
			mtk_ccci_parse_u32_words(payload, data_sz,
						 out->ccb_info_words,
						 CCCI_CCB_INFO_MAX_WORDS);
		} else if (strcmp(name, "err_trace") == 0) {
			out->has_err_trace = true;
			out->err_trace_size = data_sz;
			mtk_ccci_copy_ascii(out->err_trace_snippet,
					    sizeof(out->err_trace_snippet),
					    payload, data_sz);
		}

		out->parsed_count++;
		off = next_off;
	}

	return 0;
}

static void mtk_ccci_log_parsed_tags(struct device *dev,
				     const struct mtk_ccci_lk_info *info,
				     const struct mtk_ccci_parsed_tags *tags)
{
	u32 i;

	dev_info(dev,
		 "modem_info_v2: version=%u tag_num=%u parsed=%u md_enable_bitmap=0x%x tag_mem=0x%llx+0x%llx\n",
		 info->version, info->tag_num, tags->parsed_count,
		 info->md_enable_bitmap,
		 (unsigned long long)info->tag_mem_base,
		 (unsigned long long)info->tag_mem_size);

	dev_info(dev, "md_platform=%s md_build_ver=%s md_bank0_base=0x%llx\n",
		 tags->has_md_platform ? tags->md_platform : "<missing>",
		 tags->has_md_build_ver ? tags->md_build_ver : "<missing>",
		 tags->has_md_bank0_base ?
			(unsigned long long)tags->md_bank0_base : 0ULL);

	if (tags->has_md_mem_layout) {
		dev_info(dev, "md_mem_layout: %u blks (%u bytes)\n",
			 tags->md_mem_blk_count, tags->md_mem_layout_bytes);
		for (i = 0; i < tags->md_mem_blk_count; i++) {
			const struct mtk_ccci_md_mem_blk *b =
				&tags->md_mem_blks[i];

			dev_info(dev,
				 "  md_mem[%u]: ap=0x%llx w=[0x%08x 0x%08x 0x%08x 0x%08x]\n",
				 i, (unsigned long long)b->ap_phy_addr,
				 b->words[0], b->words[1],
				 b->words[2], b->words[3]);
		}
	}

	if (tags->has_nc_smem_layout) {
		dev_info(dev, "nc_smem_layout: num=%u count=%u (%u bytes)\n",
			 tags->has_nc_smem_num ? tags->nc_smem_num : 0,
			 tags->nc_smem_count, tags->nc_smem_layout_bytes);
		for (i = 0; i < tags->nc_smem_count; i++) {
			const struct mtk_ccci_smem_region *r =
				&tags->nc_smem[i];

			dev_info(dev,
				 "  nc_smem[%u]: ap=0x%llx w=[0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x]\n",
				 i, (unsigned long long)r->ap_phy_addr,
				 r->words[2], r->words[3], r->words[4],
				 r->words[5], r->words[6], r->words[7],
				 r->words[8], r->words[9]);
		}
	}

	if (tags->has_c_smem_layout) {
		dev_info(dev, "c_smem_layout: num=%u count=%u (%u bytes)\n",
			 tags->has_c_smem_num ? tags->c_smem_num : 0,
			 tags->c_smem_count, tags->c_smem_layout_bytes);
		for (i = 0; i < tags->c_smem_count; i++) {
			const struct mtk_ccci_smem_region *r =
				&tags->c_smem[i];

			dev_info(dev,
				 "  c_smem[%u]: ap=0x%llx w=[0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x]\n",
				 i, (unsigned long long)r->ap_phy_addr,
				 r->words[2], r->words[3], r->words[4],
				 r->words[5], r->words[6], r->words[7],
				 r->words[8], r->words[9]);
		}
	}

	if (tags->has_cache_info) {
		dev_info(dev,
			 "c_smem md1_bank4_cache_info (%u B): [0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x]\n",
			 tags->cache_info_bytes,
			 tags->cache_info_words[0], tags->cache_info_words[1],
			 tags->cache_info_words[2], tags->cache_info_words[3],
			 tags->cache_info_words[4], tags->cache_info_words[5]);
	}

	if (tags->has_cache_layout) {
		u32 words = min_t(u32, tags->cache_layout_bytes / 4,
				  CCCI_CACHE_LAYOUT_MAX_WORDS);

		dev_info(dev, "c_smem md1_bank4_cache_layout (%u B, %u words)\n",
			 tags->cache_layout_bytes, words);
		for (i = 0; i + 3 < words; i += 4) {
			dev_info(dev,
				 "  c_layout[%u..%u]: 0x%08x 0x%08x 0x%08x 0x%08x\n",
				 i, i + 3,
				 tags->cache_layout_words[i],
				 tags->cache_layout_words[i + 1],
				 tags->cache_layout_words[i + 2],
				 tags->cache_layout_words[i + 3]);
		}
	}

	if (tags->has_cache_offset)
		dev_info(dev, "c_smem md1_smem_cache_offset=0x%x\n",
			 tags->cache_offset);

	if (tags->has_ccb_info) {
		dev_info(dev,
			 "c_smem ccb_info (%u B): [0x%08x 0x%08x 0x%08x 0x%08x]\n",
			 tags->ccb_info_bytes,
			 tags->ccb_info_words[0], tags->ccb_info_words[1],
			 tags->ccb_info_words[2], tags->ccb_info_words[3]);
	}

	if (tags->has_err_trace)
		dev_warn(dev, "err_trace: present (%u bytes): %s\n",
			 tags->err_trace_size, tags->err_trace_snippet);
	else
		dev_info(dev, "err_trace: absent (no LK error trace)\n");
}

static void mtk_ccci_log_smem_reserved(struct device *dev, const char *path,
				       const char *label)
{
	struct device_node *np;
	u64 base = 0, size = 0;

	np = of_find_node_by_path(path);
	if (!np) {
		dev_info(dev, "%s: reserved-memory node absent\n", label);
		return;
	}

	if (of_property_read_reg(np, 0, &base, &size) == 0)
		dev_info(dev, "%s: reserved-memory 0x%llx+0x%llx\n",
			 label, (unsigned long long)base,
			 (unsigned long long)size);
	of_node_put(np);
}

static int mtk_ccci_probe_ccif_ro(struct device *dev)
{
	struct device_node *ccif_np;
	struct resource res;
	void __iomem *base;
	u32 con, busy, start, rchnum, irq0_mask, irq1_mask;
	u32 sram[CCIF_SRAM_PROBE_WORDS];
	int i, ret;

	ccif_np = of_find_compatible_node(NULL, NULL, "mediatek,ccci_ccif");
	if (!ccif_np) {
		dev_warn(dev, "mediatek,ccci_ccif node not found\n");
		return -ENODEV;
	}

	ret = of_address_to_resource(ccif_np, 0, &res);
	of_node_put(ccif_np);
	if (ret) {
		dev_err(dev, "failed to get ccifdriver reg[0]: %d\n", ret);
		return ret;
	}

	if (resource_size(&res) < CCIF_SRAM_BASE + CCIF_SRAM_PROBE_WORDS * 4) {
		dev_err(dev, "ccifdriver reg[0] too small: %pa\n", &res.start);
		return -EINVAL;
	}

	base = ioremap(res.start, resource_size(&res));
	if (!base) {
		dev_err(dev, "ioremap failed for CCIF %pa\n", &res.start);
		return -ENOMEM;
	}

	/* Strictly read-only MMIO inspection; zero writes. */
	con = readl(base + CCIF_CON);
	busy = readl(base + CCIF_BUSY);
	start = readl(base + CCIF_START);
	rchnum = readl(base + CCIF_RCHNUM);
	irq0_mask = readl(base + CCIF_IRQ0_MASK);
	irq1_mask = readl(base + CCIF_IRQ1_MASK);
	for (i = 0; i < CCIF_SRAM_PROBE_WORDS; i++)
		sram[i] = readl(base + CCIF_SRAM_BASE + i * 4);

	iounmap(base);

	dev_info(dev,
		 "ccif@%pa (ro): CON=0x%08x BUSY=0x%08x START=0x%08x RCHNUM=0x%08x IRQ0_MASK=0x%08x IRQ1_MASK=0x%08x\n",
		 &res.start, con, busy, start, rchnum, irq0_mask, irq1_mask);
	dev_info(dev,
		 "ccif@%pa sram[0..7]: %08x %08x %08x %08x %08x %08x %08x %08x\n",
		 &res.start,
		 sram[0], sram[1], sram[2], sram[3],
		 sram[4], sram[5], sram[6], sram[7]);

	return 0;
}

static int mtk_ccci_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *mblock_np;
	const u8 *prop;
	int prop_len = 0;
	struct mtk_ccci_lk_info lk_info;
	struct mtk_ccci_parsed_tags *tags;
	u64 mblock_base = 0, mblock_size = 0;
	const void *tag_mem;
	int ret;

	prop = of_get_property(dev->of_node, "ccci,modem_info_v2", &prop_len);
	if (!prop || prop_len < CCCI_LK_INFO_SIZE) {
		dev_err(dev, "missing or short ccci,modem_info_v2 (len=%d)\n",
			prop_len);
		return -EINVAL;
	}

	ret = mtk_ccci_parse_lk_info(prop, (size_t)prop_len, &lk_info);
	if (ret)
		return ret;

	if (lk_info.version != CCCI_LK_INFO_VER_V3) {
		dev_err(dev, "unsupported modem_info_v2 version=%u (expected %u)\n",
			lk_info.version, CCCI_LK_INFO_VER_V3);
		return -EINVAL;
	}

	mblock_np = of_find_node_by_path("/reserved-memory/mblock-25-ccci_tag_mem");
	if (!mblock_np) {
		dev_err(dev, "mblock-25-ccci_tag_mem node not found\n");
		return -ENODEV;
	}

	ret = of_property_read_reg(mblock_np, 0, &mblock_base, &mblock_size);
	of_node_put(mblock_np);
	if (ret) {
		dev_err(dev, "failed to read mblock-25-ccci_tag_mem reg: %d\n",
			ret);
		return ret;
	}

	ret = mtk_ccci_validate_tag_span(lk_info.tag_mem_base,
					 lk_info.tag_mem_size,
					 mblock_base, mblock_size);
	if (ret) {
		dev_err(dev,
			"tag span 0x%llx+0x%llx outside mblock-25 0x%llx+0x%llx\n",
			(unsigned long long)lk_info.tag_mem_base,
			(unsigned long long)lk_info.tag_mem_size,
			(unsigned long long)mblock_base,
			(unsigned long long)mblock_size);
		return ret;
	}

	tags = kzalloc(sizeof(*tags), GFP_KERNEL);
	if (!tags)
		return -ENOMEM;

	tag_mem = memremap((resource_size_t)lk_info.tag_mem_base,
			   (size_t)lk_info.tag_mem_size, MEMREMAP_WB);
	if (!tag_mem) {
		dev_err(dev, "memremap failed for 0x%llx+0x%llx\n",
			(unsigned long long)lk_info.tag_mem_base,
			(unsigned long long)lk_info.tag_mem_size);
		kfree(tags);
		return -ENOMEM;
	}

	ret = mtk_ccci_parse_tags(tag_mem, (size_t)lk_info.tag_mem_size,
				  lk_info.tag_num, tags);
	memunmap((void *)tag_mem);

	if (ret) {
		dev_err(dev, "failed to parse LK CCCI tags: %d\n", ret);
		kfree(tags);
		return ret;
	}

	mtk_ccci_log_parsed_tags(dev, &lk_info, tags);
	kfree(tags);

	mtk_ccci_log_smem_reserved(dev,
				   "/reserved-memory/mblock-30-ap_md_nc_smem",
				   "mblock-30");
	mtk_ccci_log_smem_reserved(dev,
				   "/reserved-memory/mblock-31-ap_md_c_smem",
				   "mblock-31");

	ret = mtk_ccci_probe_ccif_ro(dev);
	if (ret)
		return ret;

	return 0;
}

static void mtk_ccci_noop_pm_detach(struct device *dev, bool power_off)
{
	dev_pm_domain_set(dev, NULL);
}

/*
 * Stock vendor_boot_a FDT gives /soc/mddriver a power-domains = <&scpsys 0>
 * reference to an unbound stock scpsys node (MD1 domain is intentionally left
 * to LK). Attach a no-op pm_domain while unbound so platform_probe() enters
 * mtk_ccci_probe() without touching MD1 power domains.
 */
static struct dev_pm_domain mtk_ccci_noop_pm_domain = {
	.detach = mtk_ccci_noop_pm_detach,
};

static void mtk_ccci_clear_noop_pm_domain(void)
{
	struct device_node *np;
	struct platform_device *pdev;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mddriver");
	if (!np)
		return;

	pdev = of_find_device_by_node(np);
	of_node_put(np);
	if (!pdev)
		return;

	device_lock(&pdev->dev);
	if (!device_is_bound(&pdev->dev) &&
	    pdev->dev.pm_domain == &mtk_ccci_noop_pm_domain)
		dev_pm_domain_set(&pdev->dev, NULL);
	device_unlock(&pdev->dev);
	put_device(&pdev->dev);
}

static const struct of_device_id mtk_ccci_probe_of_match[] = {
	{ .compatible = "mediatek,mddriver" },
	{ }
};
MODULE_DEVICE_TABLE(of, mtk_ccci_probe_of_match);

static struct platform_driver mtk_ccci_probe_driver = {
	.probe = mtk_ccci_probe,
	.driver = {
		.name = "mtk-ccci-probe",
		.of_match_table = mtk_ccci_probe_of_match,
	},
};

static int __init mtk_ccci_probe_init(void)
{
	struct device_node *np;
	struct platform_device *pdev;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mddriver");
	if (np) {
		pdev = of_find_device_by_node(np);
		if (pdev) {
			device_lock(&pdev->dev);
			if (!device_is_bound(&pdev->dev) &&
			    !pdev->dev.pm_domain &&
			    of_property_present(np, "power-domains"))
				dev_pm_domain_set(&pdev->dev,
						  &mtk_ccci_noop_pm_domain);
			device_unlock(&pdev->dev);
			put_device(&pdev->dev);
		}
		of_node_put(np);
	}

	ret = platform_driver_register(&mtk_ccci_probe_driver);
	if (ret)
		mtk_ccci_clear_noop_pm_domain();

	return ret;
}
module_init(mtk_ccci_probe_init);

static void __exit mtk_ccci_probe_exit(void)
{
	platform_driver_unregister(&mtk_ccci_probe_driver);
	mtk_ccci_clear_noop_pm_domain();
}
module_exit(mtk_ccci_probe_exit);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("MediaTek MT6855 read-only LK CCCI tag and CCIF probe");
MODULE_LICENSE("GPL");
