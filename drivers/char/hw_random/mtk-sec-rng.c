// SPDX-License-Identifier: GPL-2.0
/*
 * Legacy MediaTek TF-A secure RNG driver for "arm,sec-rng" DT nodes.
 *
 * Uses MediaTek's 32-bit fast SiP SMCCC call (0x82000000 | func_num) with
 * magic argument MTK_SEC_RNG_MAGIC ("trng", 0x74726e67) in x1/w1; EL3 returns
 * four 32-bit random words in a0..a3 (all-zero on no entropy, or
 * SMCCC_RET_NOT_SUPPORTED in a0 with a1..a3 zero when unimplemented).
 */

#include <linux/arm-smccc.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/hw_random.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/string.h>
#include <linux/unaligned.h>

#define DRIVER_NAME			"mtk-sec-rng"

#define MTK_SEC_RNG_SMC_WORDS		4
#define MTK_SEC_RNG_BYTES		(sizeof(u32) * MTK_SEC_RNG_SMC_WORDS)
#define MTK_SEC_RNG_MAGIC		0x74726e67U
#define MTK_SEC_RNG_DEFAULT_QUALITY	900
#define MTK_SEC_RNG_MAX_QUALITY		1024
#define MTK_SEC_RNG_MAX_RETRIES		4

struct mtk_sec_rng {
	struct device *dev;
	struct hwrng rng;
	u32 fid;
	bool use_hvc;
};

static struct mtk_sec_rng *to_mtk_sec_rng(struct hwrng *rng)
{
	return container_of(rng, struct mtk_sec_rng, rng);
}

static int mtk_sec_rng_fetch_block(const struct mtk_sec_rng *priv,
				   u32 words[MTK_SEC_RNG_SMC_WORDS])
{
	struct arm_smccc_res res = { 0 };

	if (priv->use_hvc)
		arm_smccc_hvc(priv->fid, MTK_SEC_RNG_MAGIC, 0, 0, 0, 0, 0, 0,
			      &res);
	else
		arm_smccc_smc(priv->fid, MTK_SEC_RNG_MAGIC, 0, 0, 0, 0, 0, 0,
			      &res);

	if ((s32)res.a0 == SMCCC_RET_NOT_SUPPORTED &&
	    !res.a1 && !res.a2 && !res.a3)
		return -EOPNOTSUPP;

	if (!res.a0 && !res.a1 && !res.a2 && !res.a3)
		return -EAGAIN;

	words[0] = (u32)res.a0;
	words[1] = (u32)res.a1;
	words[2] = (u32)res.a2;
	words[3] = (u32)res.a3;

	return 0;
}

static int mtk_sec_rng_read(struct hwrng *rng, void *buf, size_t max, bool wait)
{
	struct mtk_sec_rng *priv = to_mtk_sec_rng(rng);
	u32 words[MTK_SEC_RNG_SMC_WORDS];
	u8 tmp[MTK_SEC_RNG_BYTES];
	u8 *out = buf;
	size_t copied = 0;
	unsigned int retries = 0;
	int ret = 0;

	while (copied < max) {
		size_t chunk = min(max - copied, sizeof(tmp));
		unsigned int i;

		ret = mtk_sec_rng_fetch_block(priv, words);
		if (ret == -EAGAIN && wait && retries < MTK_SEC_RNG_MAX_RETRIES) {
			retries++;
			udelay(10);
			continue;
		}
		if (ret)
			break;

		retries = 0;
		for (i = 0; i < MTK_SEC_RNG_SMC_WORDS; i++)
			put_unaligned_le32(words[i], tmp + i * sizeof(u32));

		memcpy(out + copied, tmp, chunk);
		copied += chunk;
	}

	memzero_explicit(tmp, sizeof(tmp));
	memzero_explicit(words, sizeof(words));

	if (copied)
		return copied;

	if (ret == -EAGAIN && !wait)
		return 0;

	return ret == -EOPNOTSUPP ? -ENODEV : -EIO;
}

static int mtk_sec_rng_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	u32 probe_words[MTK_SEC_RNG_SMC_WORDS];
	struct mtk_sec_rng *priv;
	const char *method;
	u16 func_num;
	u16 quality;
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;

	ret = of_property_read_string(np, "methods", &method);
	if (ret)
		return dev_err_probe(dev, ret, "missing \"methods\" property\n");

	if (!strcmp(method, "smc"))
		priv->use_hvc = false;
	else if (!strcmp(method, "hvc"))
		priv->use_hvc = true;
	else
		return dev_err_probe(dev, -EINVAL,
				     "unsupported sec-rng method \"%s\"\n",
				     method);

	ret = of_property_read_u16(np, "method-fid", &func_num);
	if (ret)
		return dev_err_probe(dev, ret,
				     "missing or invalid \"method-fid\" property\n");

	priv->fid = ARM_SMCCC_CALL_VAL(ARM_SMCCC_FAST_CALL, ARM_SMCCC_SMC_32,
				       ARM_SMCCC_OWNER_SIP, func_num);

	ret = of_property_read_u16(np, "quality", &quality);
	if (ret == -EINVAL)
		quality = MTK_SEC_RNG_DEFAULT_QUALITY;
	else if (ret)
		return dev_err_probe(dev, ret,
				     "invalid \"quality\" property\n");

	ret = mtk_sec_rng_fetch_block(priv, probe_words);
	memzero_explicit(probe_words, sizeof(probe_words));
	if (ret == -EOPNOTSUPP) {
		dev_info(dev, "sec-rng %s FID 0x%08x not supported by firmware\n",
			 method, priv->fid);
		return -ENODEV;
	}
	if (ret)
		return dev_err_probe(dev, -EIO,
				     "sec-rng %s FID 0x%08x returned no entropy\n",
				     method, priv->fid);

	priv->rng.name = DRIVER_NAME;
	priv->rng.read = mtk_sec_rng_read;
	priv->rng.quality = min_t(u16, quality, MTK_SEC_RNG_MAX_QUALITY);

	ret = devm_hwrng_register(dev, &priv->rng);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register hwrng\n");

	dev_info(dev, "registered legacy sec-rng (%s FID 0x%08x, quality %u)\n",
		 method, priv->fid, priv->rng.quality);

	return 0;
}

static const struct of_device_id mtk_sec_rng_match[] = {
	{ .compatible = "arm,sec-rng" },
	{ }
};
MODULE_DEVICE_TABLE(of, mtk_sec_rng_match);

static struct platform_driver mtk_sec_rng_driver = {
	.probe = mtk_sec_rng_probe,
	.driver = {
		.name = DRIVER_NAME,
		.of_match_table = mtk_sec_rng_match,
	},
};

module_platform_driver(mtk_sec_rng_driver);

MODULE_DESCRIPTION("MediaTek legacy TF-A sec-rng HWRNG driver");
MODULE_LICENSE("GPL");
