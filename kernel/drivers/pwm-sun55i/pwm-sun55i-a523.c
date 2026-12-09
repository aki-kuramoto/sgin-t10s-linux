// SPDX-License-Identifier: GPL-2.0-only OR MIT
// Copyright (C) 2026 Akihiro Kuramoto
/*
 * Minimal driver for the PWM controller of the Allwinner A523 ("sunxi-pwm-v201" in the
 * vendor kernel), used on the SGIN T10S for the panel backlight (PWM0 channel 0, PD23).
 *
 * The register layout is the one of the Allwinner D1/T113 PWM, as in the D1 and T113 user
 * manuals (the register names below are the manuals'). Aleksandr Shubin's pwm-sun20i driver,
 * posted for mainline but not in Linux v7.3.8, drives the same block on the D1/T113, and
 * MidG971's trimui_smart_pro_s uses it on the A523. This is a separate, smaller driver.
 * The layout:
 *   PCCR(pair)  0x20 + 4 * (ch / 2)  clock of a channel pair: bits 3:0 divider 2^M,
 *                                    bits 8:7 source (0: 24 MHz oscillator)
 *   PCGR        0x40                 bit ch: clock gate of the channel
 *   PER         0x80                 bit ch: channel enable
 *   PCR(ch)     0x100 + 0x20 * ch    bits 7:0 prescaler K (divide by K + 1),
 *                                    bit 8 active state (1: high)
 *   PPR(ch)     0x104 + 0x20 * ch    bits 31:16 period cycles - 1, bits 15:0 active cycles
 *
 * The stock U-Boot leaves channel 0 running at 50 kHz from the 24 MHz oscillator;
 * get_state() reads that back so that the backlight does not flicker at probe.
 * Only the 24 MHz source is used. The two channels of a pair share the divider M.
 */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pwm.h>
#include <linux/reset.h>

#define PWM_PCCR(ch)		(0x20 + 4 * ((ch) / 2))
#define  PCCR_DIV_M		GENMASK(3, 0)
#define  PCCR_SRC		GENMASK(8, 7)
#define PWM_PCGR		0x40
#define PWM_PER			0x80
#define PWM_PCR(ch)		(0x100 + 0x20 * (ch))
#define  PCR_PRESCAL_K		GENMASK(7, 0)
#define  PCR_ACT_STA		BIT(8)
#define PWM_PPR(ch)		(0x104 + 0x20 * (ch))
#define  PPR_ENTIRE		GENMASK(31, 16)
#define  PPR_ACT		GENMASK(15, 0)

#define SUN55I_PWM_CHANNELS	16
#define SUN55I_PWM_MAX_DIV_M	8
#define SUN55I_PWM_MAX_CYCLES	0x10000

struct sun55i_pwm {
	void __iomem *base;
	struct clk *bus_clk;
	unsigned long rate;	/* 24 MHz oscillator */
	spinlock_t lock;
};

static struct sun55i_pwm *to_sun55i_pwm(struct pwm_chip *chip)
{
	return pwmchip_get_drvdata(chip);
}

static int sun55i_pwm_get_state(struct pwm_chip *chip, struct pwm_device *pwm,
				struct pwm_state *state)
{
	struct sun55i_pwm *p = to_sun55i_pwm(chip);
	unsigned int ch = pwm->hwpwm;
	u32 pccr, pcr, ppr, per;
	u64 div;

	pccr = readl(p->base + PWM_PCCR(ch));
	pcr = readl(p->base + PWM_PCR(ch));
	ppr = readl(p->base + PWM_PPR(ch));
	per = readl(p->base + PWM_PER);

	if (FIELD_GET(PCCR_SRC, pccr) != 0) {
		/* Not our clock source: report it as off. */
		state->enabled = false;
		return 0;
	}

	div = (u64)(FIELD_GET(PCR_PRESCAL_K, pcr) + 1) << FIELD_GET(PCCR_DIV_M, pccr);
	state->enabled = !!(per & BIT(ch));
	state->polarity = (pcr & PCR_ACT_STA) ? PWM_POLARITY_NORMAL : PWM_POLARITY_INVERSED;
	state->period = DIV64_U64_ROUND_UP((FIELD_GET(PPR_ENTIRE, ppr) + 1) * div * NSEC_PER_SEC,
					   p->rate);
	state->duty_cycle = DIV64_U64_ROUND_UP(FIELD_GET(PPR_ACT, ppr) * div * NSEC_PER_SEC,
					       p->rate);
	if (state->duty_cycle > state->period)
		state->duty_cycle = state->period;
	return 0;
}

static int sun55i_pwm_apply(struct pwm_chip *chip, struct pwm_device *pwm,
			    const struct pwm_state *state)
{
	struct sun55i_pwm *p = to_sun55i_pwm(chip);
	unsigned int ch = pwm->hwpwm, partner = ch ^ 1;
	u64 cycles, act, k;
	unsigned int m, m_first = 0, m_last = SUN55I_PWM_MAX_DIV_M;
	u32 pccr, pcr, val;
	unsigned long flags;

	spin_lock_irqsave(&p->lock, flags);

	if (!state->enabled) {
		writel(readl(p->base + PWM_PER) & ~BIT(ch), p->base + PWM_PER);
		writel(readl(p->base + PWM_PCGR) & ~BIT(ch), p->base + PWM_PCGR);
		spin_unlock_irqrestore(&p->lock, flags);
		return 0;
	}

	pccr = readl(p->base + PWM_PCCR(ch));
	/* The other channel of the pair is running: keep its divider. */
	if (readl(p->base + PWM_PER) & BIT(partner))
		m_first = m_last = FIELD_GET(PCCR_DIV_M, pccr);

	cycles = mul_u64_u64_div_u64(state->period, p->rate, NSEC_PER_SEC);
	for (m = m_first; m <= m_last; m++) {
		k = DIV64_U64_ROUND_UP(cycles >> m, SUN55I_PWM_MAX_CYCLES);
		if (k == 0)
			k = 1;
		if (k <= 256)
			break;
	}
	if (m > m_last || (cycles >> m) / k == 0) {
		spin_unlock_irqrestore(&p->lock, flags);
		return -EINVAL;
	}

	act = mul_u64_u64_div_u64(state->duty_cycle, p->rate, NSEC_PER_SEC);
	act = (act >> m) / k;
	cycles = (cycles >> m) / k;
	if (act > cycles)
		act = cycles;

	pccr &= ~(PCCR_DIV_M | PCCR_SRC);
	pccr |= FIELD_PREP(PCCR_DIV_M, m);
	writel(pccr, p->base + PWM_PCCR(ch));

	pcr = readl(p->base + PWM_PCR(ch));
	pcr &= ~(PCR_PRESCAL_K | PCR_ACT_STA);
	pcr |= FIELD_PREP(PCR_PRESCAL_K, k - 1);
	if (state->polarity == PWM_POLARITY_NORMAL)
		pcr |= PCR_ACT_STA;
	writel(pcr, p->base + PWM_PCR(ch));

	val = FIELD_PREP(PPR_ENTIRE, cycles - 1) | FIELD_PREP(PPR_ACT, act);
	writel(val, p->base + PWM_PPR(ch));

	writel(readl(p->base + PWM_PCGR) | BIT(ch), p->base + PWM_PCGR);
	writel(readl(p->base + PWM_PER) | BIT(ch), p->base + PWM_PER);

	spin_unlock_irqrestore(&p->lock, flags);
	return 0;
}

static const struct pwm_ops sun55i_pwm_ops = {
	.apply = sun55i_pwm_apply,
	.get_state = sun55i_pwm_get_state,
};

static int sun55i_pwm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pwm_chip *chip;
	struct sun55i_pwm *p;
	struct reset_control *rst;
	struct clk *hosc;
	int ret;

	chip = devm_pwmchip_alloc(dev, SUN55I_PWM_CHANNELS, sizeof(*p));
	if (IS_ERR(chip))
		return PTR_ERR(chip);
	p = to_sun55i_pwm(chip);
	spin_lock_init(&p->lock);

	p->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p->base))
		return PTR_ERR(p->base);

	p->bus_clk = devm_clk_get_enabled(dev, "bus");
	if (IS_ERR(p->bus_clk))
		return dev_err_probe(dev, PTR_ERR(p->bus_clk), "no bus clock\n");

	hosc = devm_clk_get_enabled(dev, "hosc");
	if (IS_ERR(hosc))
		return dev_err_probe(dev, PTR_ERR(hosc), "no hosc clock\n");
	p->rate = clk_get_rate(hosc);
	if (!p->rate)
		return dev_err_probe(dev, -EINVAL, "hosc rate is 0\n");

	/* Shared and never asserted here: the backlight may already be running. */
	rst = devm_reset_control_get_shared_deasserted(dev, NULL);
	if (IS_ERR(rst))
		return dev_err_probe(dev, PTR_ERR(rst), "no reset\n");

	chip->ops = &sun55i_pwm_ops;
	ret = devm_pwmchip_add(dev, chip);
	if (ret)
		return dev_err_probe(dev, ret, "cannot add the PWM chip\n");
	return 0;
}

static const struct of_device_id sun55i_pwm_of_match[] = {
	{ .compatible = "allwinner,sun55i-a523-pwm" },
	{ }
};
MODULE_DEVICE_TABLE(of, sun55i_pwm_of_match);

static struct platform_driver sun55i_pwm_driver = {
	.driver = {
		.name = "sun55i-a523-pwm",
		.of_match_table = sun55i_pwm_of_match,
	},
	.probe = sun55i_pwm_probe,
};
module_platform_driver(sun55i_pwm_driver);

MODULE_DESCRIPTION("Allwinner A523 PWM (minimal)");
MODULE_LICENSE("Dual MIT/GPL");
