// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Bounded RX/TX data-path engine for MediaTek MT6855 / Gen97 DPMAIF v3 (#97).
 *
 * Descriptor ownership, BAT/FRG refill, PIT sequence/packet reassembly,
 * Gen97 8-byte UL DRB framing, and TX completion release follow:
 *   - drivers/net/wwan/t7xx/t7xx_hif_dpmaif_rx.c
 *   - drivers/net/wwan/t7xx/t7xx_hif_dpmaif_tx.c
 *   - drivers/net/wwan/t7xx/t7xx_hif_dpmaif.c
 */

#include <linux/errno.h>
#include <linux/export.h>
#include <linux/module.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>

#include "mtk-dpmaif-data.h"
#include "mtk-dpmaif-desc.h"
#include "mtk-dpmaif-net.h"
#include "mtk-dpmaif-plat.h"

static bool dpmaif_data_ops_valid(const struct mtk_dpmaif_data_ops *ops)
{
	if (!ops)
		return false;

	return ops->mem_alloc && ops->mem_free &&
	       ops->rx_skb_alloc && ops->skb_free &&
	       ops->rx_skb_set_data &&
	       ops->rx_frag_alloc && ops->rx_frag_free &&
	       ops->rx_skb_add_frag &&
	       ops->dma_map_rx_skb && ops->dma_unmap_rx_skb &&
	       ops->dma_map_rx_frag && ops->dma_unmap_rx_frag &&
	       ops->dma_sync_pit_cpu &&
	       ops->tx_skb_inspect && ops->tx_dma_map_seg &&
	       ops->tx_dma_unmap_seg;
}

static bool dpmaif_data_active(const struct mtk_dpmaif_data_state *data)
{
	return data && data->initialized && data->started &&
	       !data->tearing_down && data->plat &&
	       data->plat->hw_initialized && data->net &&
	       data->net->initialized;
}

static u32 dpmaif_min_u32(u32 a, u32 b)
{
	return (a < b) ? a : b;
}

void mtk_dpmaif_data_cfg_init_defaults(struct mtk_dpmaif_data_cfg *cfg,
				       const struct mtk_dpmaif_plat_cfg *plat_cfg,
				       const struct mtk_dpmaif_net_cfg *net_cfg)
{
	u32 bat_cnt = MTK_DPMAIF_DEFAULT_BAT_ENTRIES;
	u32 pit_cnt = MTK_DPMAIF_DEFAULT_PIT_ENTRIES;
	u32 drb_cnt = MTK_DPMAIF_DEFAULT_DRB_ENTRIES;
	u32 txq_num = MTK_DPMAIF_V3_TXQ_NUM;
	u32 max_mtu = MTK_DPMAIF_NET_MAX_MTU;
	bool enable_frg = true;

	if (!cfg)
		return;

	if (plat_cfg) {
		bat_cnt = plat_cfg->dl_bat_entry_size;
		pit_cnt = plat_cfg->dl_pit_entry_size;
		drb_cnt = plat_cfg->ul_drb_entry_size;
		txq_num = plat_cfg->txq_num;
		enable_frg = plat_cfg->enable_frg;
	}
	if (net_cfg) {
		if (net_cfg->txq_num >= 1U && net_cfg->txq_num < txq_num)
			txq_num = net_cfg->txq_num;
		if (net_cfg->max_mtu >= MTK_DPMAIF_NET_MIN_MTU &&
		    net_cfg->max_mtu <= MTK_DPMAIF_NET_MAX_MTU)
			max_mtu = net_cfg->max_mtu;
	}

	if (bat_cnt < MTK_DPMAIF_MIN_RING_ENTRIES)
		bat_cnt = MTK_DPMAIF_MIN_RING_ENTRIES;
	if (pit_cnt < MTK_DPMAIF_MIN_RING_ENTRIES)
		pit_cnt = MTK_DPMAIF_MIN_RING_ENTRIES;
	if (drb_cnt < MTK_DPMAIF_MIN_RING_ENTRIES)
		drb_cnt = MTK_DPMAIF_MIN_RING_ENTRIES;

	memset(cfg, 0, sizeof(*cfg));
	cfg->bat_cnt = bat_cnt;
	cfg->pit_cnt = pit_cnt;
	cfg->drb_cnt = drb_cnt;
	cfg->txq_num = txq_num;
	cfg->enable_frg = enable_frg;
	cfg->bat_buf_sz = enable_frg ? MTK_DPMAIF_HW_BAT_PKTBUF_FRG :
				       MTK_DPMAIF_HW_BAT_PKTBUF_NOFRG;
	cfg->frg_buf_sz = enable_frg ? MTK_DPMAIF_HW_FRG_PKTBUF : 0U;
	cfg->max_mtu = max_mtu;
	cfg->bat_rel_thres = dpmaif_min_u32(MTK_DPMAIF_DATA_BAT_REL_THRES,
					    bat_cnt - 1U);
	cfg->pit_rel_thres = dpmaif_min_u32(MTK_DPMAIF_DATA_PIT_REL_THRES,
					    pit_cnt - 1U);
	cfg->pit_notify_batch = dpmaif_min_u32(MTK_DPMAIF_DATA_PIT_NOTIFY_CNT,
					       pit_cnt - 1U);
	cfg->pit_seq_poll_iters = MTK_DPMAIF_DATA_PIT_SEQ_POLLS;
	cfg->tx_stop_thres = dpmaif_min_u32(MTK_DPMAIF_DATA_MAX_TX_SEGS + 1U,
					    drb_cnt - 1U);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_cfg_init_defaults);

int mtk_dpmaif_data_validate_cfg(const struct mtk_dpmaif_data_cfg *cfg,
				 const struct mtk_dpmaif_plat_cfg *plat_cfg,
				 const struct mtk_dpmaif_net_cfg *net_cfg)
{
	u32 max_txq = MTK_DPMAIF_V3_TXQ_NUM;

	if (!cfg)
		return -EINVAL;

	if (cfg->bat_cnt < MTK_DPMAIF_MIN_RING_ENTRIES ||
	    cfg->bat_cnt > MTK_DPMAIF_MAX_BAT_ENTRIES)
		return -EINVAL;

	if (cfg->pit_cnt != cfg->bat_cnt * 2U ||
	    cfg->pit_cnt > MTK_DPMAIF_MAX_PIT_ENTRIES)
		return -EINVAL;

	if (cfg->drb_cnt < MTK_DPMAIF_MIN_RING_ENTRIES ||
	    cfg->drb_cnt > MTK_DPMAIF_MAX_DRB_ENTRIES)
		return -EINVAL;

	if (plat_cfg) {
		if (cfg->bat_cnt != plat_cfg->dl_bat_entry_size ||
		    cfg->pit_cnt != plat_cfg->dl_pit_entry_size ||
		    cfg->drb_cnt != plat_cfg->ul_drb_entry_size ||
		    cfg->enable_frg != plat_cfg->enable_frg)
			return -EINVAL;
		if (plat_cfg->txq_num < max_txq)
			max_txq = plat_cfg->txq_num;
	}

	if (net_cfg) {
		if (net_cfg->txq_num < max_txq)
			max_txq = net_cfg->txq_num;
		if (cfg->max_mtu > net_cfg->max_mtu)
			return -EINVAL;
	}

	if (cfg->txq_num == 0U || cfg->txq_num > max_txq)
		return -EINVAL;

	if (cfg->bat_buf_sz == 0U || cfg->bat_buf_sz > 0xffffU)
		return -EINVAL;

	if (cfg->enable_frg) {
		if (cfg->frg_buf_sz == 0U || cfg->frg_buf_sz > 0xffffU)
			return -EINVAL;
	} else if (cfg->frg_buf_sz != 0U) {
		return -EINVAL;
	}

	if (cfg->max_mtu < MTK_DPMAIF_NET_MIN_MTU ||
	    cfg->max_mtu > MTK_DPMAIF_NET_MAX_MTU)
		return -EINVAL;

	if (cfg->bat_rel_thres == 0U || cfg->bat_rel_thres >= cfg->bat_cnt)
		return -EINVAL;

	if (cfg->pit_rel_thres == 0U || cfg->pit_rel_thres >= cfg->pit_cnt)
		return -EINVAL;

	if (cfg->pit_notify_batch == 0U ||
	    cfg->pit_notify_batch >= cfg->pit_cnt)
		return -EINVAL;

	if (cfg->pit_seq_poll_iters == 0U)
		return -EINVAL;

	if (cfg->tx_stop_thres >= cfg->drb_cnt)
		return -EINVAL;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_validate_cfg);

static void *dpmaif_ring_entry_ptr(const struct mtk_dpmaif_dma_buf *buf,
				   u32 idx, size_t desc_size)
{
	return (u8 *)buf->va + (size_t)idx * desc_size;
}

static void dpmaif_data_free_bat_slot(struct mtk_dpmaif_data_state *data,
				      struct mtk_dpmaif_bat_pool *pool,
				      u32 idx)
{
	const struct mtk_dpmaif_data_ops *ops = data->ops;

	if (!pool->is_frag) {
		struct mtk_dpmaif_bat_slot *slot = &pool->bat_slots[idx];

		if (slot->skb) {
			ops->dma_unmap_rx_skb(ops->priv, slot->dma_addr,
					      slot->data_len);
			ops->skb_free(ops->priv, slot->skb);
			memset(slot, 0, sizeof(*slot));
		}
	} else {
		struct mtk_dpmaif_frg_slot *slot = &pool->frg_slots[idx];

		if (slot->page) {
			ops->dma_unmap_rx_frag(ops->priv, slot->dma_addr,
					       slot->data_len);
			ops->rx_frag_free(ops->priv, slot->page);
			memset(slot, 0, sizeof(*slot));
		}
	}
}

static void dpmaif_data_destroy_pool(struct mtk_dpmaif_data_state *data,
				     struct mtk_dpmaif_bat_pool *pool)
{
	const struct mtk_dpmaif_data_ops *ops = data->ops;
	u32 i;

	if (pool->bat_slots || pool->frg_slots) {
		for (i = 0U; i < pool->ring.size; i++)
			dpmaif_data_free_bat_slot(data, pool, i);
	}

	if (pool->bat_slots) {
		ops->mem_free(ops->priv, pool->bat_slots);
		pool->bat_slots = NULL;
	}
	if (pool->frg_slots) {
		ops->mem_free(ops->priv, pool->frg_slots);
		pool->frg_slots = NULL;
	}
	if (pool->done_map) {
		ops->mem_free(ops->priv, pool->done_map);
		pool->done_map = NULL;
	}
	pool->done_cnt = 0U;
	memset(&pool->ring, 0, sizeof(pool->ring));
}

static int dpmaif_data_init_pool(struct mtk_dpmaif_data_state *data,
				 struct mtk_dpmaif_bat_pool *pool,
				 u32 size, bool is_frag)
{
	const struct mtk_dpmaif_data_ops *ops = data->ops;
	size_t slot_sz;
	int ret;

	memset(pool, 0, sizeof(*pool));
	spin_lock_init(&pool->lock);
	pool->is_frag = is_frag;

	ret = mtk_dpmaif_ring_init(&pool->ring, size);
	if (ret)
		return ret;

	slot_sz = is_frag ? sizeof(struct mtk_dpmaif_frg_slot) :
			    sizeof(struct mtk_dpmaif_bat_slot);
	if ((size_t)size > ((size_t)-1) / slot_sz)
		return -EOVERFLOW;

	if (is_frag) {
		pool->frg_slots = ops->mem_alloc(ops->priv,
						 (size_t)size * slot_sz);
		if (!pool->frg_slots)
			return -ENOMEM;
		memset(pool->frg_slots, 0, (size_t)size * slot_sz);
	} else {
		pool->bat_slots = ops->mem_alloc(ops->priv,
						 (size_t)size * slot_sz);
		if (!pool->bat_slots)
			return -ENOMEM;
		memset(pool->bat_slots, 0, (size_t)size * slot_sz);
	}

	pool->done_map = ops->mem_alloc(ops->priv, size);
	if (!pool->done_map) {
		dpmaif_data_destroy_pool(data, pool);
		return -ENOMEM;
	}
	memset(pool->done_map, 0, size);
	return 0;
}

static int dpmaif_data_alloc_bat_entry(struct mtk_dpmaif_data_state *data,
				       struct mtk_dpmaif_bat_pool *pool,
				       u32 idx)
{
	const struct mtk_dpmaif_data_ops *ops = data->ops;
	struct mtk_dpmaif_bat_desc desc;
	unsigned long flags;
	void *hw_ring;
	int ret;

	memset(&desc, 0, sizeof(desc));

	if (!pool->is_frag) {
		struct mtk_dpmaif_bat_slot *slot = &pool->bat_slots[idx];
		struct sk_buff *skb;
		u64 dma_addr = 0ULL;

		spin_lock_irqsave(&pool->lock, flags);
		if (slot->skb) {
			spin_unlock_irqrestore(&pool->lock, flags);
			return -EEXIST;
		}
		spin_unlock_irqrestore(&pool->lock, flags);

		skb = ops->rx_skb_alloc(ops->priv, data->cfg.bat_buf_sz);
		if (!skb)
			return -ENOMEM;

		ret = ops->dma_map_rx_skb(ops->priv, skb, data->cfg.bat_buf_sz,
					  &dma_addr);
		if (ret || dma_addr > MTK_DPMAIF_MAX_DMA_ADDR) {
			if (!ret)
				ops->dma_unmap_rx_skb(ops->priv, dma_addr,
						      data->cfg.bat_buf_sz);
			ops->skb_free(ops->priv, skb);
			return ret ? ret : -EFAULT;
		}

		desc.dma_addr = dma_addr;
		hw_ring = dpmaif_ring_entry_ptr(&data->plat->bat_buf, idx,
						MTK_DPMAIF_DL_BAT_SIZE);
		ret = mtk_dpmaif_pack_bat(&desc, hw_ring,
					  MTK_DPMAIF_DL_BAT_SIZE);
		if (ret) {
			ops->dma_unmap_rx_skb(ops->priv, dma_addr,
					      data->cfg.bat_buf_sz);
			ops->skb_free(ops->priv, skb);
			return ret;
		}

		spin_lock_irqsave(&pool->lock, flags);
		slot->skb = skb;
		slot->dma_addr = dma_addr;
		slot->data_len = data->cfg.bat_buf_sz;
		spin_unlock_irqrestore(&pool->lock, flags);
		return 0;
	}

	{
		struct mtk_dpmaif_frg_slot *slot = &pool->frg_slots[idx];
		u32 offset = 0U;
		struct page *page;
		u64 dma_addr = 0ULL;

		spin_lock_irqsave(&pool->lock, flags);
		if (slot->page) {
			spin_unlock_irqrestore(&pool->lock, flags);
			return -EEXIST;
		}
		spin_unlock_irqrestore(&pool->lock, flags);

		page = ops->rx_frag_alloc(ops->priv, data->cfg.frg_buf_sz,
					  &offset);
		if (!page)
			return -ENOMEM;

		ret = ops->dma_map_rx_frag(ops->priv, page, offset,
					   data->cfg.frg_buf_sz, &dma_addr);
		if (ret || dma_addr > MTK_DPMAIF_MAX_DMA_ADDR) {
			if (!ret)
				ops->dma_unmap_rx_frag(ops->priv, dma_addr,
						       data->cfg.frg_buf_sz);
			ops->rx_frag_free(ops->priv, page);
			return ret ? ret : -EFAULT;
		}

		desc.dma_addr = dma_addr;
		hw_ring = dpmaif_ring_entry_ptr(&data->plat->frg_buf, idx,
						MTK_DPMAIF_DL_BAT_SIZE);
		ret = mtk_dpmaif_pack_bat(&desc, hw_ring,
					  MTK_DPMAIF_DL_BAT_SIZE);
		if (ret) {
			ops->dma_unmap_rx_frag(ops->priv, dma_addr,
					       data->cfg.frg_buf_sz);
			ops->rx_frag_free(ops->priv, page);
			return ret;
		}

		spin_lock_irqsave(&pool->lock, flags);
		slot->page = page;
		slot->dma_addr = dma_addr;
		slot->offset = offset;
		slot->data_len = data->cfg.frg_buf_sz;
		spin_unlock_irqrestore(&pool->lock, flags);
		return 0;
	}
}

static int dpmaif_data_populate_pool(struct mtk_dpmaif_data_state *data,
				     struct mtk_dpmaif_bat_pool *pool,
				     u32 count)
{
	u32 start_wr = pool->ring.wr_idx;
	u32 i = 0U;
	int ret;

	if (count == 0U)
		return 0;

	for (i = 0U; i < count; i++) {
		u32 idx = 0U;

		ret = mtk_dpmaif_ring_next_idx(pool->ring.size, start_wr, i,
					       &idx);
		if (ret)
			goto err_unwind;

		ret = dpmaif_data_alloc_bat_entry(data, pool, idx);
		if (ret)
			goto err_unwind;
	}

	ret = mtk_dpmaif_ring_produce(&pool->ring, count);
	if (ret)
		goto err_unwind;

	ret = mtk_dpmaif_plat_add_dl_bat(data->plat, (u16)count,
					 pool->is_frag);
	if (ret) {
		pool->ring.wr_idx = start_wr;
		goto err_unwind;
	}

	return 0;

err_unwind:
	while (i > 0U) {
		u32 idx = 0U;

		i--;
		if (mtk_dpmaif_ring_next_idx(pool->ring.size, start_wr, i,
					     &idx) == 0)
			dpmaif_data_free_bat_slot(data, pool, idx);
	}
	return ret;
}

static int dpmaif_data_refill_pool(struct mtk_dpmaif_data_state *data,
				   struct mtk_dpmaif_bat_pool *pool)
{
	u32 in_use = 0U, hw_consumed = 0U, contig = 0U, rel_cnt = 0U;
	u32 free_slots = 0U, alloc_cnt = 0U, start_wr;
	unsigned long flags;
	u16 hw_ridx = 0U;
	u32 i;
	int ret;

	spin_lock_irqsave(&pool->lock, flags);
	if (pool->refilling) {
		spin_unlock_irqrestore(&pool->lock, flags);
		return -EBUSY;
	}
	pool->refilling = true;
	spin_unlock_irqrestore(&pool->lock, flags);

	ret = mtk_dpmaif_plat_read_dl_bat_ridx(data->plat, pool->is_frag,
					       &hw_ridx);
	if (ret)
		goto out_clear_refill;

	spin_lock_irqsave(&pool->lock, flags);
	ret = mtk_dpmaif_ring_readable(pool->ring.size, pool->ring.rel_idx,
				       pool->ring.wr_idx, &in_use);
	if (ret) {
		spin_unlock_irqrestore(&pool->lock, flags);
		goto out_clear_refill;
	}

	ret = mtk_dpmaif_ring_readable(pool->ring.size, pool->ring.rel_idx,
				       hw_ridx, &hw_consumed);
	if (ret || hw_consumed > in_use) {
		spin_unlock_irqrestore(&pool->lock, flags);
		ret = ret ? ret : -ERANGE;
		goto out_clear_refill;
	}

	for (contig = 0U; contig < hw_consumed; contig++) {
		u32 idx = 0U;

		if (mtk_dpmaif_ring_next_idx(pool->ring.size,
					     pool->ring.rel_idx,
					     contig, &idx))
			break;
		if (!pool->done_map[idx])
			break;
	}

	rel_cnt = contig;
	if (rel_cnt > 0U) {
		for (i = 0U; i < rel_cnt; i++) {
			u32 idx = 0U;

			(void)mtk_dpmaif_ring_next_idx(pool->ring.size,
						       pool->ring.rel_idx,
						       i, &idx);
			pool->done_map[idx] = 0U;
		}
		if (pool->done_cnt >= rel_cnt)
			pool->done_cnt -= rel_cnt;
		else
			pool->done_cnt = 0U;
		(void)mtk_dpmaif_ring_next_idx(pool->ring.size,
					       pool->ring.rel_idx,
					       rel_cnt, &pool->ring.rel_idx);
	}

	(void)mtk_dpmaif_ring_writeable(pool->ring.size, pool->ring.rel_idx,
					pool->ring.wr_idx, &free_slots);
	start_wr = pool->ring.wr_idx;
	spin_unlock_irqrestore(&pool->lock, flags);

	if (free_slots == 0U) {
		ret = 0;
		goto out_clear_refill;
	}

	for (i = 0U; i < free_slots; i++) {
		u32 idx = 0U;

		if (mtk_dpmaif_ring_next_idx(pool->ring.size, start_wr, i,
					     &idx))
			break;
		if (dpmaif_data_alloc_bat_entry(data, pool, idx))
			break;
		alloc_cnt++;
	}

	if (alloc_cnt == 0U) {
		ret = -ENOMEM;
		goto out_clear_refill;
	}

	spin_lock_irqsave(&pool->lock, flags);
	ret = mtk_dpmaif_ring_produce(&pool->ring, alloc_cnt);
	spin_unlock_irqrestore(&pool->lock, flags);
	if (ret)
		goto err_free_allocs;

	ret = mtk_dpmaif_plat_add_dl_bat(data->plat, (u16)alloc_cnt,
					 pool->is_frag);
	if (ret) {
		spin_lock_irqsave(&pool->lock, flags);
		pool->ring.wr_idx = start_wr;
		spin_unlock_irqrestore(&pool->lock, flags);
		goto err_free_allocs;
	}

	ret = (alloc_cnt < free_slots) ? -ENOMEM : 0;
	goto out_clear_refill;

err_free_allocs:
	while (alloc_cnt > 0U) {
		u32 idx = 0U;

		alloc_cnt--;
		if (mtk_dpmaif_ring_next_idx(pool->ring.size, start_wr,
					     alloc_cnt, &idx) == 0) {
			spin_lock_irqsave(&pool->lock, flags);
			if (!pool->is_frag) {
				struct mtk_dpmaif_bat_slot s =
					pool->bat_slots[idx];

				memset(&pool->bat_slots[idx], 0,
				       sizeof(pool->bat_slots[idx]));
				spin_unlock_irqrestore(&pool->lock, flags);
				if (s.skb) {
					data->ops->dma_unmap_rx_skb(data->ops->priv,
								    s.dma_addr,
								    s.data_len);
					data->ops->skb_free(data->ops->priv,
							    s.skb);
				}
			} else {
				struct mtk_dpmaif_frg_slot s =
					pool->frg_slots[idx];

				memset(&pool->frg_slots[idx], 0,
				       sizeof(pool->frg_slots[idx]));
				spin_unlock_irqrestore(&pool->lock, flags);
				if (s.page) {
					data->ops->dma_unmap_rx_frag(data->ops->priv,
								     s.dma_addr,
								     s.data_len);
					data->ops->rx_frag_free(data->ops->priv,
								s.page);
				}
			}
		}
	}

out_clear_refill:
	spin_lock_irqsave(&pool->lock, flags);
	pool->refilling = false;
	spin_unlock_irqrestore(&pool->lock, flags);
	return ret;
}

int mtk_dpmaif_data_refill_rx(struct mtk_dpmaif_data_state *data)
{
	unsigned long flags;
	int ret, frg_ret = 0;

	if (!dpmaif_data_active(data))
		return -ENODEV;

	spin_lock_irqsave(&data->rx.refill_lock, flags);
	if (!dpmaif_data_active(data)) {
		spin_unlock_irqrestore(&data->rx.refill_lock, flags);
		return -ENODEV;
	}
	data->rx.refill_calls++;
	ret = dpmaif_data_refill_pool(data, &data->rx.bat);
	if (data->cfg.enable_frg)
		frg_ret = dpmaif_data_refill_pool(data, &data->rx.frg);
	spin_unlock_irqrestore(&data->rx.refill_lock, flags);

	return ret ? ret : frg_ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_refill_rx);

static void dpmaif_data_reset_rx_asm(struct mtk_dpmaif_data_state *data)
{
	struct mtk_dpmaif_rx_asm *asm_pkt = &data->rx.asm_pkt;

	if (asm_pkt->cur_skb) {
		data->ops->skb_free(data->ops->priv, asm_pkt->cur_skb);
		asm_pkt->cur_skb = NULL;
	}
	memset(asm_pkt, 0, sizeof(*asm_pkt));
}

static int dpmaif_data_claim_bat_slot(struct mtk_dpmaif_data_state *data,
				    u16 bid,
				    struct mtk_dpmaif_bat_slot *slot_out)
{
	struct mtk_dpmaif_bat_pool *pool = &data->rx.bat;
	unsigned long flags;

	if (bid >= pool->ring.size)
		return -ERANGE;

	spin_lock_irqsave(&pool->lock, flags);
	if (!pool->bat_slots || !pool->bat_slots[bid].skb ||
	    pool->done_map[bid]) {
		spin_unlock_irqrestore(&pool->lock, flags);
		return -EINVAL;
	}
	*slot_out = pool->bat_slots[bid];
	memset(&pool->bat_slots[bid], 0, sizeof(pool->bat_slots[bid]));
	pool->done_map[bid] = 1U;
	pool->done_cnt++;
	spin_unlock_irqrestore(&pool->lock, flags);

	data->ops->dma_unmap_rx_skb(data->ops->priv, slot_out->dma_addr,
				    slot_out->data_len);
	return 0;
}

static int dpmaif_data_claim_frg_slot(struct mtk_dpmaif_data_state *data,
				    u16 bid,
				    struct mtk_dpmaif_frg_slot *slot_out)
{
	struct mtk_dpmaif_bat_pool *pool = &data->rx.frg;
	unsigned long flags;

	if (!data->cfg.enable_frg || !pool->frg_slots ||
	    pool->ring.size == 0U)
		return -EPROTO;

	if (bid >= pool->ring.size)
		return -ERANGE;

	spin_lock_irqsave(&pool->lock, flags);
	if (!pool->frg_slots[bid].page || pool->done_map[bid]) {
		spin_unlock_irqrestore(&pool->lock, flags);
		return -EINVAL;
	}
	*slot_out = pool->frg_slots[bid];
	memset(&pool->frg_slots[bid], 0, sizeof(pool->frg_slots[bid]));
	pool->done_map[bid] = 1U;
	pool->done_cnt++;
	spin_unlock_irqrestore(&pool->lock, flags);

	data->ops->dma_unmap_rx_frag(data->ops->priv, slot_out->dma_addr,
				     slot_out->data_len);
	return 0;
}

static int dpmaif_data_consume_normal_pd(struct mtk_dpmaif_data_state *data,
					 const struct mtk_dpmaif_pit_pd *pd)
{
	struct mtk_dpmaif_rx_asm *asm_pkt = &data->rx.asm_pkt;
	const struct mtk_dpmaif_data_ops *ops = data->ops;
	struct mtk_dpmaif_bat_slot slot_copy;
	struct sk_buff *skb;
	u64 offset;
	int ret;

	/* Reclaim the HW-consumed BAT slot first so malformed PDs never stall refill. */
	ret = dpmaif_data_claim_bat_slot(data, pd->buffer_id, &slot_copy);
	if (ret)
		return ret;

	skb = slot_copy.skb;
	if (!asm_pkt->msg_received || asm_pkt->err_payload ||
	    asm_pkt->cur_skb || asm_pkt->pd_cnt != 0U) {
		ops->skb_free(ops->priv, skb);
		return -EPROTO;
	}

	if (pd->data_len == 0U || pd->data_len > data->cfg.bat_buf_sz ||
	    pd->data_addr < slot_copy.dma_addr) {
		ops->skb_free(ops->priv, skb);
		return -EMSGSIZE;
	}

	offset = pd->data_addr - slot_copy.dma_addr;
	if (offset > slot_copy.data_len ||
	    offset + (u64)pd->data_len > slot_copy.data_len) {
		ops->skb_free(ops->priv, skb);
		return -ENOBUFS;
	}

	ret = ops->rx_skb_set_data(ops->priv, skb, (u32)offset, pd->data_len);
	if (ret) {
		ops->skb_free(ops->priv, skb);
		return ret;
	}

	asm_pkt->cur_skb = skb;
	asm_pkt->pds[asm_pkt->pd_cnt++] = *pd;
	return 0;
}

static int dpmaif_data_consume_frag_pd(struct mtk_dpmaif_data_state *data,
				       const struct mtk_dpmaif_pit_pd *pd)
{
	struct mtk_dpmaif_rx_asm *asm_pkt = &data->rx.asm_pkt;
	const struct mtk_dpmaif_data_ops *ops = data->ops;
	struct mtk_dpmaif_frg_slot slot_copy;
	u64 delta, total_off;
	int ret;

	/* Reclaim the HW-consumed FRG slot first so malformed PDs never stall refill. */
	ret = dpmaif_data_claim_frg_slot(data, pd->buffer_id, &slot_copy);
	if (ret)
		return ret;

	if (!asm_pkt->msg_received || asm_pkt->err_payload ||
	    !asm_pkt->cur_skb || asm_pkt->pd_cnt == 0U ||
	    asm_pkt->pd_cnt >= MTK_DPMAIF_DATA_MAX_RX_PDS) {
		ops->rx_frag_free(ops->priv, slot_copy.page);
		return -EPROTO;
	}

	if (pd->data_len == 0U || pd->data_len > data->cfg.frg_buf_sz ||
	    pd->data_addr < slot_copy.dma_addr) {
		ops->rx_frag_free(ops->priv, slot_copy.page);
		return -EMSGSIZE;
	}

	delta = pd->data_addr - slot_copy.dma_addr;
	if (delta > slot_copy.data_len ||
	    delta + (u64)pd->data_len > slot_copy.data_len) {
		ops->rx_frag_free(ops->priv, slot_copy.page);
		return -ENOBUFS;
	}

	total_off = (u64)slot_copy.offset + delta;
	if (total_off > U32_MAX) {
		ops->rx_frag_free(ops->priv, slot_copy.page);
		return -ERANGE;
	}

	ret = ops->rx_skb_add_frag(ops->priv, asm_pkt->cur_skb,
				   slot_copy.page, (u32)total_off,
				   pd->data_len, slot_copy.data_len);
	if (ret) {
		ops->rx_frag_free(ops->priv, slot_copy.page);
		return ret;
	}

	asm_pkt->pds[asm_pkt->pd_cnt++] = *pd;
	return 0;
}

static void dpmaif_data_finish_rx_pkt(struct mtk_dpmaif_data_state *data,
				      u32 rxq_idx, u32 *recv_pkts)
{
	struct mtk_dpmaif_rx_asm *asm_pkt = &data->rx.asm_pkt;
	struct sk_buff *skb = asm_pkt->cur_skb;
	bool csum_unnecessary = false;
	u32 total_len = 0U;
	int ret;

	asm_pkt->cur_skb = NULL;

	if (asm_pkt->err_payload || !asm_pkt->msg_received || !skb) {
		if (skb)
			data->ops->skb_free(data->ops->priv, skb);
		data->rx.rx_errors++;
		goto out_reset;
	}

	if (asm_pkt->msg.dp) {
		data->ops->skb_free(data->ops->priv, skb);
		data->rx.rx_dropped++;
		goto out_reset;
	}

	ret = mtk_dpmaif_validate_rx_pkt(&asm_pkt->msg, asm_pkt->pds,
					 asm_pkt->pd_cnt, data->cfg.bat_buf_sz,
					 data->cfg.frg_buf_sz,
					 data->cfg.max_mtu, &total_len);
	if (ret) {
		data->ops->skb_free(data->ops->priv, skb);
		data->rx.rx_errors++;
		goto out_reset;
	}

	if (mtk_dpmaif_ccmni_to_ch(asm_pkt->msg.channel_id, NULL, NULL, NULL)) {
		data->ops->skb_free(data->ops->priv, skb);
		data->rx.rx_dropped++;
		goto out_reset;
	}

	ret = mtk_dpmaif_validate_rx_csum(asm_pkt->msg.check_sum,
					  asm_pkt->msg.error_bit,
					  &csum_unnecessary);
	if (ret) {
		data->ops->skb_free(data->ops->priv, skb);
		data->rx.rx_errors++;
		goto out_reset;
	}

	ret = mtk_dpmaif_net_rx_deliver(data->net, rxq_idx,
					asm_pkt->msg.channel_id, skb,
					asm_pkt->msg.ip, csum_unnecessary);
	if (ret) {
		data->rx.rx_dropped++;
	} else {
		data->rx.rx_packets++;
		data->rx.rx_bytes += total_len;
	}

out_reset:
	(*recv_pkts)++;
	memset(asm_pkt, 0, sizeof(*asm_pkt));
}

static int dpmaif_data_read_pit_checked(struct mtk_dpmaif_data_state *data,
					u32 cur_pit,
					struct mtk_dpmaif_pit_desc *pit_out)
{
	u32 max_iters = data->rx.pit_seq_stalled ? 1U :
						   data->cfg.pit_seq_poll_iters;
	u8 obs_seq = 0U;
	u32 iter;

	for (iter = 0U; iter < max_iters; iter++) {
		void *entry = dpmaif_ring_entry_ptr(&data->plat->pit_buf,
						    cur_pit,
						    MTK_DPMAIF_DL_PIT_SIZE);
		u8 seq;
		int ret;

		if (data->plat->cfg.cacheable_pit)
			data->ops->dma_sync_pit_cpu(data->ops->priv,
						    &data->plat->pit_buf,
						    (size_t)cur_pit *
						    MTK_DPMAIF_DL_PIT_SIZE,
						    MTK_DPMAIF_DL_PIT_SIZE);

		ret = mtk_dpmaif_parse_pit(entry, MTK_DPMAIF_DL_PIT_SIZE,
					   pit_out);
		if (ret)
			return ret;

		seq = (pit_out->packet_type == MTK_DPMAIF_PIT_PT_PD) ?
		      pit_out->pd.pit_seq : pit_out->msg.pit_seq;
		obs_seq = seq;
		if (seq == data->rx.expect_pit_seq) {
			data->rx.expect_pit_seq++;
			if (data->rx.expect_pit_seq >=
			    MTK_DPMAIF_DL_PIT_SEQ_VALUE)
				data->rx.expect_pit_seq = 0U;
			data->rx.pit_seq_consec_tmo = 0U;
			data->rx.pit_seq_stalled = false;
			return 0;
		}

		if (iter + 1U < max_iters && data->ops->udelay)
			data->ops->udelay(data->ops->priv, 20U);
	}

	data->rx.pit_seq_timeouts++;
	if (data->rx.pit_seq_consec_tmo < U32_MAX)
		data->rx.pit_seq_consec_tmo++;
	data->rx.last_pit_seq_idx = cur_pit;
	data->rx.last_pit_seq_obs = obs_seq;
	data->rx.last_pit_seq_exp = data->rx.expect_pit_seq;

	if (data->rx.pit_seq_consec_tmo >= MTK_DPMAIF_DATA_PIT_SEQ_MAX_RETRY) {
		if (!data->rx.pit_seq_stalled) {
			data->rx.pit_seq_stalled = true;
			data->rx.pit_seq_mismatches++;
			data->rx.rx_errors++;
			if (data->ops->pit_seq_err)
				data->ops->pit_seq_err(data->ops->priv,
						       cur_pit, obs_seq,
						       data->rx.expect_pit_seq,
						       data->rx.pit_seq_timeouts,
						       data->rx.pit_seq_consec_tmo);
		}
		return -EIO;
	}

	if (data->rx.pit_seq_consec_tmo == 1U && data->ops->pit_seq_err)
		data->ops->pit_seq_err(data->ops->priv, cur_pit, obs_seq,
				       data->rx.expect_pit_seq,
				       data->rx.pit_seq_timeouts,
				       data->rx.pit_seq_consec_tmo);
	return -EAGAIN;
}

static int dpmaif_data_release_pit(struct mtk_dpmaif_data_state *data)
{
	while (data->rx.pit_remain_rel > 0U) {
		u32 chunk = dpmaif_min_u32(data->rx.pit_remain_rel,
					   data->rx.pit_ring.size - 1U);
		int ret;

		ret = mtk_dpmaif_plat_add_dl_pit(data->plat, chunk);
		if (ret)
			return ret;

		ret = mtk_dpmaif_ring_release(&data->rx.pit_ring, chunk);
		if (ret)
			return ret;

		data->rx.pit_remain_rel -= chunk;
	}

	return 0;
}

static bool dpmaif_data_pool_needs_refill(struct mtk_dpmaif_bat_pool *pool,
					  u32 thres)
{
	unsigned long flags;
	u32 free_slots = 0U;
	bool need;

	spin_lock_irqsave(&pool->lock, flags);
	if (mtk_dpmaif_ring_writeable(pool->ring.size, pool->ring.rel_idx,
				      pool->ring.wr_idx, &free_slots))
		free_slots = 0U;
	need = (pool->done_cnt + free_slots >= thres);
	spin_unlock_irqrestore(&pool->lock, flags);
	return need;
}

static void dpmaif_data_trigger_refill(struct mtk_dpmaif_data_state *data)
{
	bool need_bat = dpmaif_data_pool_needs_refill(&data->rx.bat,
						     data->cfg.bat_rel_thres);
	bool need_frg = data->cfg.enable_frg &&
			dpmaif_data_pool_needs_refill(&data->rx.frg,
						      data->cfg.bat_rel_thres);

	if (!need_bat && !need_frg)
		return;

	if (data->ops->schedule_rx_refill)
		data->ops->schedule_rx_refill(data->ops->priv);
	else
		(void)mtk_dpmaif_data_refill_rx(data);
}

int mtk_dpmaif_data_rx_poll(void *priv, u32 rxq_idx, int budget, bool *more)
{
	struct mtk_dpmaif_data_state *data = priv;
	struct mtk_dpmaif_rx_asm *asm_pkt;
	u32 hw_pit_widx = 0U, pit_avail = 0U;
	u32 processed = 0U, recv_pkts = 0U;
	bool seq_pending = false, seq_fatal = false;
	int ret;

	if (more)
		*more = false;

	if (!dpmaif_data_active(data) || rxq_idx != 0U)
		return -ENODEV;

	if (budget <= 0)
		return 0;

	ret = mtk_dpmaif_plat_read_dl_pit_widx(data->plat, &hw_pit_widx);
	if (ret) {
		data->rx.rx_errors++;
		return ret;
	}

	ret = mtk_dpmaif_ring_readable(data->rx.pit_ring.size,
				       data->rx.pit_ring.rd_idx,
				       hw_pit_widx, &pit_avail);
	if (ret ||
	    pit_avail > data->rx.pit_ring.size - 1U - data->rx.pit_remain_rel) {
		data->rx.rx_errors++;
		return ret ? ret : -ERANGE;
	}
	data->rx.pit_ring.wr_idx = hw_pit_widx;

	asm_pkt = &data->rx.asm_pkt;

	while (processed < pit_avail) {
		struct mtk_dpmaif_pit_desc pit;
		u32 cur_pit;

		if (!asm_pkt->msg_received && !asm_pkt->pd_started &&
		    recv_pkts >= (u32)budget)
			break;

		cur_pit = data->rx.pit_ring.rd_idx;
		ret = dpmaif_data_read_pit_checked(data, cur_pit, &pit);
		if (ret == -EAGAIN) {
			seq_pending = true;
			break;
		}
		if (ret == -EIO) {
			seq_fatal = true;
			break;
		}
		if (ret) {
			data->rx.rx_errors++;
			break;
		}

		if (pit.packet_type == MTK_DPMAIF_PIT_PT_MSG) {
			if (asm_pkt->msg_received || asm_pkt->pd_started) {
				data->rx.rx_errors++;
				dpmaif_data_reset_rx_asm(data);
			}
			asm_pkt->msg = pit.msg;
			asm_pkt->msg_received = true;
			if (pit.msg.c_bit != 1U)
				asm_pkt->err_payload = true;
		} else {
			asm_pkt->pd_started = true;
			if (pit.pd.buffer_type == MTK_DPMAIF_BUF_NORMAL) {
				if (dpmaif_data_consume_normal_pd(data, &pit.pd))
					asm_pkt->err_payload = true;
			} else {
				if (dpmaif_data_consume_frag_pd(data, &pit.pd))
					asm_pkt->err_payload = true;
			}

			if (pit.pd.c_bit == 0U)
				dpmaif_data_finish_rx_pkt(data, rxq_idx,
							  &recv_pkts);
		}

		ret = mtk_dpmaif_ring_consume(&data->rx.pit_ring, 1U);
		if (ret) {
			data->rx.rx_errors++;
			break;
		}

		data->rx.pit_remain_rel++;
		processed++;

		if (data->rx.pit_remain_rel >= data->cfg.pit_notify_batch) {
			if (dpmaif_data_release_pit(data)) {
				data->rx.rx_errors++;
				break;
			}
			dpmaif_data_trigger_refill(data);
		}
	}

	if (data->rx.pit_remain_rel >= data->cfg.pit_rel_thres) {
		if (dpmaif_data_release_pit(data))
			data->rx.rx_errors++;
	}

	dpmaif_data_trigger_refill(data);
	(void)mtk_dpmaif_plat_clr_ip_busy(data->plat);

	if (more)
		*more = !seq_fatal && (seq_pending || (processed < pit_avail));

	if (seq_fatal && recv_pkts == 0U)
		return -EIO;

	return (int)recv_pkts;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_rx_poll);

void mtk_dpmaif_data_rx_unmask(void *priv, u32 rxq_idx)
{
	struct mtk_dpmaif_data_state *data = priv;

	if (!dpmaif_data_active(data) || rxq_idx != 0U)
		return;

	(void)mtk_dpmaif_plat_clr_ip_busy(data->plat);
	(void)mtk_dpmaif_plat_unmask_dl_rx(data->plat);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_rx_unmask);

int mtk_dpmaif_data_tx_submit(void *priv, u8 if_id, u8 txq_idx,
			      struct sk_buff *skb)
{
	struct mtk_dpmaif_data_state *data = priv;
	u16 seg_lens[MTK_DPMAIF_DATA_MAX_TX_SEGS];
	u64 seg_dma[MTK_DPMAIF_DATA_MAX_TX_SEGS];
	struct mtk_dpmaif_txq_data *txq;
	struct mtk_dpmaif_drb_desc drb;
	bool csum_partial = false, high_prio = false;
	bool need_ipv4_csum = false, need_l4_csum = false;
	u32 pkt_len = 0U, free_drbs = 0U, send_cnt;
	u32 start_wr, slot_idx, mapped = 0U, i;
	size_t seg_cnt = 0U;
	unsigned long flags;
	u8 ip_ver = 0U;
	bool notify_full = false;
	int ret;

	if (!skb)
		return -EINVAL;

	if (!dpmaif_data_active(data))
		return -ENODEV;

	if (txq_idx >= data->cfg.txq_num)
		return -EINVAL;

	txq = &data->txq[txq_idx];
	if (!txq->started)
		return -ENODEV;

	ret = mtk_dpmaif_ccmni_to_ch(if_id, NULL, NULL, NULL);
	if (ret)
		return ret;

	ret = data->ops->tx_skb_inspect(data->ops->priv, skb, &pkt_len,
					&ip_ver, &csum_partial, &high_prio,
					seg_lens, ARRAY_SIZE(seg_lens),
					&seg_cnt);
	if (ret)
		return ret;

	ret = mtk_dpmaif_validate_tx_pkt(pkt_len, seg_lens, seg_cnt,
					 data->cfg.max_mtu, ip_ver,
					 csum_partial, &need_ipv4_csum,
					 &need_l4_csum);
	if (ret)
		return ret;

	send_cnt = 1U + (u32)seg_cnt;

	spin_lock_irqsave(&txq->lock, flags);
	if (!txq->started || data->tearing_down) {
		spin_unlock_irqrestore(&txq->lock, flags);
		return -ENODEV;
	}

	ret = mtk_dpmaif_ring_writeable(txq->ring.size, txq->ring.rel_idx,
					txq->ring.wr_idx, &free_drbs);
	if (ret) {
		spin_unlock_irqrestore(&txq->lock, flags);
		return ret;
	}
	if (free_drbs < send_cnt) {
		txq->tx_busy_cnt++;
		spin_unlock_irqrestore(&txq->lock, flags);
		return -EBUSY;
	}

	for (i = 0U; i < (u32)seg_cnt; i++) {
		u64 dma_addr = 0ULL;

		ret = data->ops->tx_dma_map_seg(data->ops->priv, skb, i,
						&dma_addr);
		if (ret || dma_addr > MTK_DPMAIF_MAX_DMA_ADDR) {
			if (!ret)
				data->ops->tx_dma_unmap_seg(data->ops->priv,
							    dma_addr,
							    seg_lens[i],
							    i > 0U);
			ret = ret ? ret : -EFAULT;
			goto err_unmap;
		}
		seg_dma[i] = dma_addr;
		mapped++;
	}

	start_wr = txq->ring.wr_idx;

	memset(&drb, 0, sizeof(drb));
	drb.dtyp = MTK_DPMAIF_DRB_DTYP_MSG;
	drb.msg.c_bit = 1U;
	drb.msg.packet_len = (u16)pkt_len;
	drb.msg.count_l = high_prio ? MTK_DPMAIF_DATA_TX_PRIO_CNTL : 0U;
	drb.msg.channel_id = if_id;
	drb.msg.ipv4 = need_ipv4_csum ? 1U : 0U;
	drb.msg.l4 = need_l4_csum ? 1U : 0U;

	ret = mtk_dpmaif_pack_drb(&drb,
				  dpmaif_ring_entry_ptr(&data->plat->drb_buf[txq_idx],
							start_wr,
							MTK_DPMAIF_UL_DRB_SIZE),
				  MTK_DPMAIF_UL_DRB_SIZE);
	if (ret)
		goto err_unmap;

	txq->slots[start_wr].skb = skb;
	txq->slots[start_wr].dma_addr = 0ULL;
	txq->slots[start_wr].data_len = 0U;
	txq->slots[start_wr].is_msg = true;
	txq->slots[start_wr].is_frag = false;
	txq->slots[start_wr].is_last = false;

	for (i = 0U; i < (u32)seg_cnt; i++) {
		bool is_last = (i == (u32)seg_cnt - 1U);

		ret = mtk_dpmaif_ring_next_idx(txq->ring.size, start_wr,
					       i + 1U, &slot_idx);
		if (ret)
			goto err_clear_slots;

		memset(&drb, 0, sizeof(drb));
		drb.dtyp = MTK_DPMAIF_DRB_DTYP_PD;
		drb.pd.c_bit = is_last ? 0U : 1U;
		drb.pd.data_len = seg_lens[i];
		drb.pd.data_addr = seg_dma[i];

		ret = mtk_dpmaif_pack_drb(&drb,
					  dpmaif_ring_entry_ptr(&data->plat->drb_buf[txq_idx],
								slot_idx,
								MTK_DPMAIF_UL_DRB_SIZE),
					  MTK_DPMAIF_UL_DRB_SIZE);
		if (ret)
			goto err_clear_slots;

		txq->slots[slot_idx].skb = skb;
		txq->slots[slot_idx].dma_addr = seg_dma[i];
		txq->slots[slot_idx].data_len = seg_lens[i];
		txq->slots[slot_idx].is_msg = false;
		txq->slots[slot_idx].is_frag = (i > 0U);
		txq->slots[slot_idx].is_last = is_last;
	}

	ret = mtk_dpmaif_ring_produce(&txq->ring, send_cnt);
	if (ret)
		goto err_clear_slots;

	ret = mtk_dpmaif_plat_add_ul_drb(data->plat, txq_idx, (u16)send_cnt);
	if (ret) {
		txq->ring.wr_idx = start_wr;
		goto err_clear_slots;
	}

	txq->tx_packets++;
	txq->tx_bytes += pkt_len;
	txq->tx_drbs += send_cnt;
	if (free_drbs - send_cnt <= data->cfg.tx_stop_thres)
		notify_full = true;
	spin_unlock_irqrestore(&txq->lock, flags);

	if (notify_full) {
		bool re_wake = false;
		u32 cur_free = 0U;

		(void)mtk_dpmaif_net_tx_full_notify(data->net, txq_idx);
		spin_lock_irqsave(&txq->lock, flags);
		if (txq->started && !data->tearing_down &&
		    mtk_dpmaif_ring_writeable(txq->ring.size,
					      txq->ring.rel_idx,
					      txq->ring.wr_idx,
					      &cur_free) == 0 &&
		    cur_free > data->cfg.tx_stop_thres)
			re_wake = true;
		spin_unlock_irqrestore(&txq->lock, flags);
		if (re_wake)
			(void)mtk_dpmaif_net_tx_done_notify(data->net, txq_idx,
							    0U);
	}

	return 0;

err_clear_slots:
	for (i = 0U; i < send_cnt; i++) {
		if (mtk_dpmaif_ring_next_idx(txq->ring.size, start_wr, i,
					     &slot_idx) == 0)
			memset(&txq->slots[slot_idx], 0,
			       sizeof(txq->slots[slot_idx]));
	}
err_unmap:
	while (mapped > 0U) {
		mapped--;
		data->ops->tx_dma_unmap_seg(data->ops->priv, seg_dma[mapped],
					    seg_lens[mapped], mapped > 0U);
	}
	txq->tx_errors++;
	spin_unlock_irqrestore(&txq->lock, flags);
	return (ret == -ENOSPC) ? -EBUSY : ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_tx_submit);

int mtk_dpmaif_data_tx_done(struct mtk_dpmaif_data_state *data, u8 txq_idx,
			    u32 budget)
{
	struct mtk_dpmaif_txq_data *txq;
	u32 outstanding = 0U, hw_consumed = 0U, to_rel, i;
	u32 released_pkts = 0U;
	u16 hw_ridx = 0U;
	unsigned long flags;
	bool need_again = false;
	int ret;

	if (!dpmaif_data_active(data) || txq_idx >= data->cfg.txq_num)
		return -ENODEV;

	if (budget == 0U)
		return 0;

	txq = &data->txq[txq_idx];

	ret = mtk_dpmaif_plat_read_ul_drb_ridx(data->plat, txq_idx, &hw_ridx);
	if (ret) {
		spin_lock_irqsave(&txq->lock, flags);
		if (txq->started && !data->tearing_down)
			txq->tx_errors++;
		spin_unlock_irqrestore(&txq->lock, flags);
		return ret;
	}

	spin_lock_irqsave(&txq->lock, flags);
	if (!txq->started || data->tearing_down) {
		spin_unlock_irqrestore(&txq->lock, flags);
		return -ENODEV;
	}

	ret = mtk_dpmaif_ring_readable(txq->ring.size, txq->ring.rel_idx,
				       txq->ring.wr_idx, &outstanding);
	if (ret) {
		txq->tx_errors++;
		spin_unlock_irqrestore(&txq->lock, flags);
		return ret;
	}

	ret = mtk_dpmaif_ring_readable(txq->ring.size, txq->ring.rel_idx,
				       hw_ridx, &hw_consumed);
	if (ret || hw_consumed > outstanding) {
		txq->tx_errors++;
		spin_unlock_irqrestore(&txq->lock, flags);
		return ret ? ret : -ERANGE;
	}

	txq->ring.rd_idx = hw_ridx;
	to_rel = dpmaif_min_u32(hw_consumed, budget);

	for (i = 0U; i < to_rel; i++) {
		u32 idx = txq->ring.rel_idx;
		struct mtk_dpmaif_drb_slot slot = txq->slots[idx];

		memset(&txq->slots[idx], 0, sizeof(txq->slots[idx]));
		(void)mtk_dpmaif_ring_next_idx(txq->ring.size, idx, 1U,
					       &txq->ring.rel_idx);

		if (!slot.is_msg && slot.data_len > 0U)
			data->ops->tx_dma_unmap_seg(data->ops->priv,
						    slot.dma_addr,
						    slot.data_len,
						    slot.is_frag);

		if (slot.is_last && slot.skb) {
			data->ops->skb_free(data->ops->priv, slot.skb);
			released_pkts++;
		}
	}

	txq->tx_done_cnt += to_rel;
	need_again = (to_rel < hw_consumed);
	spin_unlock_irqrestore(&txq->lock, flags);

	if (released_pkts > 0U)
		(void)mtk_dpmaif_net_tx_done_notify(data->net, txq_idx,
						    released_pkts);

	(void)mtk_dpmaif_plat_clr_ip_busy(data->plat);

	if (need_again)
		return -EAGAIN;

	(void)mtk_dpmaif_plat_unmask_ul_tx(data->plat, txq_idx);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_tx_done);

int mtk_dpmaif_data_init(struct mtk_dpmaif_data_state *data,
			 struct mtk_dpmaif_plat_state *plat,
			 struct mtk_dpmaif_net_state *net,
			 bool allow_md1_release_guard,
			 bool allow_dpmaif_probe_guard,
			 const struct mtk_dpmaif_data_cfg *cfg,
			 const struct mtk_dpmaif_data_ops *ops)
{
	u32 q;
	int ret;

	/* Never initialize data-path rings unless both runtime guards are on. */
	if (!allow_md1_release_guard || !allow_dpmaif_probe_guard)
		return -EPERM;

	if (!data || !plat || !net || !cfg || !dpmaif_data_ops_valid(ops))
		return -EINVAL;

	if (!plat->hw_initialized)
		return -ENODEV;

	ret = mtk_dpmaif_data_validate_cfg(cfg, &plat->cfg,
					   net->initialized ? &net->cfg : NULL);
	if (ret)
		return ret;

	memset(data, 0, sizeof(*data));
	data->cfg = *cfg;
	data->ops_copy = *ops;
	data->ops = &data->ops_copy;
	data->plat = plat;
	data->net = net;
	spin_lock_init(&data->rx.refill_lock);
	for (q = 0U; q < MTK_DPMAIF_V3_TXQ_NUM; q++)
		spin_lock_init(&data->txq[q].lock);

	ret = mtk_dpmaif_ring_init(&data->rx.pit_ring, cfg->pit_cnt);
	if (ret)
		goto err_unwind;

	ret = dpmaif_data_init_pool(data, &data->rx.bat, cfg->bat_cnt, false);
	if (ret)
		goto err_unwind;

	if (cfg->enable_frg) {
		ret = dpmaif_data_init_pool(data, &data->rx.frg, cfg->bat_cnt,
					    true);
		if (ret)
			goto err_unwind;
	}

	for (q = 0U; q < cfg->txq_num; q++) {
		struct mtk_dpmaif_txq_data *txq = &data->txq[q];
		size_t bytes;

		ret = mtk_dpmaif_ring_init(&txq->ring, cfg->drb_cnt);
		if (ret)
			goto err_unwind;

		if ((size_t)cfg->drb_cnt >
		    ((size_t)-1) / sizeof(*txq->slots)) {
			ret = -EOVERFLOW;
			goto err_unwind;
		}
		bytes = (size_t)cfg->drb_cnt * sizeof(*txq->slots);
		txq->slots = ops->mem_alloc(ops->priv, bytes);
		if (!txq->slots) {
			ret = -ENOMEM;
			goto err_unwind;
		}
		memset(txq->slots, 0, bytes);
	}

	ret = dpmaif_data_populate_pool(data, &data->rx.bat,
					cfg->bat_cnt - 1U);
	if (ret)
		goto err_unwind;

	if (cfg->enable_frg) {
		ret = dpmaif_data_populate_pool(data, &data->rx.frg,
						cfg->bat_cnt - 1U);
		if (ret)
			goto err_unwind;
	}

	data->initialized = true;
	return 0;

err_unwind:
	mtk_dpmaif_data_teardown(data);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_init);

int mtk_dpmaif_data_start(struct mtk_dpmaif_data_state *data,
			  bool allow_md1_release_guard,
			  bool allow_dpmaif_probe_guard)
{
	u32 q;

	if (!allow_md1_release_guard || !allow_dpmaif_probe_guard)
		return -EPERM;

	if (!data || !data->initialized || data->tearing_down ||
	    !data->plat || !data->plat->hw_initialized)
		return -ENODEV;

	/*
	 * Enable DL FRG + normal BAT queues after initial BAT/FRG population,
	 * matching stock ccci_dpmaif_bat_start_v3() (0x20e80..0x20eb0).
	 */
	if (data->cfg.enable_frg) {
		int ret = mtk_dpmaif_plat_set_dl_bat_en(data->plat, true, true);

		if (ret)
			return ret;
	}
	{
		int ret = mtk_dpmaif_plat_set_dl_bat_en(data->plat, true, false);

		if (ret) {
			if (data->cfg.enable_frg)
				(void)mtk_dpmaif_plat_set_dl_bat_en(data->plat,
								    false, true);
			return ret;
		}
	}

	for (q = 0U; q < data->cfg.txq_num; q++) {
		unsigned long flags;

		spin_lock_irqsave(&data->txq[q].lock, flags);
		data->txq[q].started = true;
		spin_unlock_irqrestore(&data->txq[q].lock, flags);
	}

	data->started = true;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_start);

void mtk_dpmaif_data_stop(struct mtk_dpmaif_data_state *data)
{
	u32 q;

	if (!data)
		return;

	data->started = false;
	if (data->plat && data->plat->hw_initialized) {
		(void)mtk_dpmaif_plat_set_dl_bat_en(data->plat, false, false);
		if (data->cfg.enable_frg)
			(void)mtk_dpmaif_plat_set_dl_bat_en(data->plat, false,
							    true);
	}
	for (q = 0U; q < MTK_DPMAIF_V3_TXQ_NUM; q++) {
		unsigned long flags;

		spin_lock_irqsave(&data->txq[q].lock, flags);
		data->txq[q].started = false;
		spin_unlock_irqrestore(&data->txq[q].lock, flags);
	}
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_stop);

void mtk_dpmaif_data_teardown(struct mtk_dpmaif_data_state *data)
{
	const struct mtk_dpmaif_data_ops *ops;
	u32 q;

	if (!data || !data->ops)
		return;

	ops = data->ops;
	data->tearing_down = true;
	mtk_dpmaif_data_stop(data);

	for (q = 0U; q < MTK_DPMAIF_V3_TXQ_NUM; q++) {
		struct mtk_dpmaif_txq_data *txq = &data->txq[q];
		u32 i;

		if (txq->slots) {
			for (i = 0U; i < txq->ring.size; i++) {
				struct mtk_dpmaif_drb_slot *slot =
					&txq->slots[i];

				if (!slot->is_msg && slot->data_len > 0U)
					ops->tx_dma_unmap_seg(ops->priv,
							      slot->dma_addr,
							      slot->data_len,
							      slot->is_frag);
				if (slot->is_last && slot->skb)
					ops->skb_free(ops->priv, slot->skb);
			}
			ops->mem_free(ops->priv, txq->slots);
			txq->slots = NULL;
		}
		memset(&txq->ring, 0, sizeof(txq->ring));
	}

	dpmaif_data_reset_rx_asm(data);
	dpmaif_data_destroy_pool(data, &data->rx.frg);
	dpmaif_data_destroy_pool(data, &data->rx.bat);
	memset(&data->rx.pit_ring, 0, sizeof(data->rx.pit_ring));

	data->initialized = false;
	data->plat = NULL;
	data->net = NULL;
	data->ops = NULL;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_teardown);

void mtk_dpmaif_data_get_net_ops(struct mtk_dpmaif_net_ops *net_ops,
				 struct mtk_dpmaif_data_state *data)
{
	if (!net_ops)
		return;

	memset(net_ops, 0, sizeof(*net_ops));
	net_ops->priv = data;
	net_ops->rx_poll = mtk_dpmaif_data_rx_poll;
	net_ops->rx_unmask = mtk_dpmaif_data_rx_unmask;
	net_ops->tx_submit = mtk_dpmaif_data_tx_submit;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_data_get_net_ops);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("MediaTek MT6855 Gen97 DPMAIF v3 bounded RX/TX data path");
MODULE_LICENSE("GPL");
