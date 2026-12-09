// SPDX-License-Identifier: GPL-2.0-only OR MIT
// Copyright (C) 2026 Akihiro Kuramoto
/*
 * Chipone ICNL9951R based MIPI DSI panel: JT101 (800x1280, 4 lanes, video mode),
 * as used in the SGIN T10S tablet.
 *
 * The init sequence is the panel vendor's, as sent by the stock U-Boot (ICNL9951R_JT101). It is
 * not in this repository: panel_init_table.h is made from your own tablet's U-Boot by
 * tools/panel-init-table.py, and kernel/build.sh puts it here. The mode timings and the panel size
 * are from the vendor device tree.
 * The panel only accepts LP commands while the DSI clock lane is in HS mode,
 * so the DSI host must have started the HS clock before prepare().
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <drm/drm_connector.h>
#include <drm/drm_of.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#include "panel_init_table.h"

struct icnl9951r_desc {
	const struct drm_display_mode *mode;
	const u8 *init;
	size_t init_len;
	unsigned int lanes;
	unsigned long mode_flags;
};

struct icnl9951r {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	const struct icnl9951r_desc *desc;
	struct gpio_desc *reset;
	struct regulator *power;
	enum drm_panel_orientation orientation;
};

static inline struct icnl9951r *to_icnl(struct drm_panel *p)
{
	return container_of(p, struct icnl9951r, panel);
}

static int icnl9951r_send_init(struct icnl9951r *ctx)
{
	const u8 *p = ctx->desc->init, *end = p + ctx->desc->init_len;
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	while (p < end && !dsi_ctx.accum_err) {
		if (p[0] == 0) {
			msleep(p[1]);
			p += 2;
			continue;
		}
		mipi_dsi_dcs_write_buffer_multi(&dsi_ctx, p + 1, p[0]);
		p += 1 + p[0];
	}
	return dsi_ctx.accum_err;
}

static int icnl9951r_prepare(struct drm_panel *panel)
{
	struct icnl9951r *ctx = to_icnl(panel);
	int ret;

	if (ctx->power) {
		ret = regulator_enable(ctx->power);
		if (ret)
			return ret;
		msleep(10);
	}

	gpiod_set_value_cansleep(ctx->reset, 1);
	msleep(20);
	gpiod_set_value_cansleep(ctx->reset, 0);
	msleep(120);

	ret = icnl9951r_send_init(ctx);
	if (ret) {
		dev_err(panel->dev, "init sequence failed: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset, 1);
		if (ctx->power)
			regulator_disable(ctx->power);
	}
	return ret;
}

static int icnl9951r_unprepare(struct drm_panel *panel)
{
	struct icnl9951r *ctx = to_icnl(panel);
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 20);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 120);
	if (dsi_ctx.accum_err)
		dev_warn(panel->dev, "power off commands failed: %d\n", dsi_ctx.accum_err);

	gpiod_set_value_cansleep(ctx->reset, 1);
	if (ctx->power)
		regulator_disable(ctx->power);
	return 0;
}

static int icnl9951r_get_modes(struct drm_panel *panel, struct drm_connector *conn)
{
	struct icnl9951r *ctx = to_icnl(panel);
	struct drm_display_mode *m = drm_mode_duplicate(conn->dev, ctx->desc->mode);

	if (!m)
		return -ENOMEM;
	drm_mode_set_name(m);
	m->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	conn->display_info.width_mm = m->width_mm;
	conn->display_info.height_mm = m->height_mm;
	drm_mode_probed_add(conn, m);
	return 1;
}

static enum drm_panel_orientation icnl9951r_get_orientation(struct drm_panel *panel)
{
	return to_icnl(panel)->orientation;
}

static const struct drm_panel_funcs icnl9951r_funcs = {
	.prepare = icnl9951r_prepare,
	.unprepare = icnl9951r_unprepare,
	.get_modes = icnl9951r_get_modes,
	.get_orientation = icnl9951r_get_orientation,
};

/* stock DT: dclk 77 MHz, ht 884, hbp 44, hspw 4, vt 1454, vbp 24, vspw 4,
 * lcd_width 131 mm, lcd_height 209 mm */
static const struct drm_display_mode jt101_mode = {
	.clock = 77000,
	.hdisplay = 800, .hsync_start = 840, .hsync_end = 844, .htotal = 884,
	.vdisplay = 1280, .vsync_start = 1430, .vsync_end = 1434, .vtotal = 1454,
	.width_mm = 131, .height_mm = 209,
};

static const struct icnl9951r_desc jt101_desc = {
	.mode = &jt101_mode,
	.init = jt101_panel_init,
	.init_len = sizeof(jt101_panel_init),
	.lanes = 4,
	.mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE |
		      MIPI_DSI_MODE_LPM,
};

static int icnl9951r_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct icnl9951r *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct icnl9951r, panel, &icnl9951r_funcs,
				   DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);
	ctx->dsi = dsi;
	ctx->desc = of_device_get_match_data(dev);

	ctx->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset))
		return dev_err_probe(dev, PTR_ERR(ctx->reset), "reset gpio\n");
	ctx->power = devm_regulator_get_optional(dev, "power");
	if (IS_ERR(ctx->power)) {
		if (PTR_ERR(ctx->power) != -ENODEV)
			return dev_err_probe(dev, PTR_ERR(ctx->power), "power supply\n");
		ctx->power = NULL;
	}

	ctx->panel.prepare_prev_first = true;
	ret = drm_of_get_panel_orientation(dev->of_node, &ctx->orientation);
	if (ret)
		return dev_err_probe(dev, ret, "rotation\n");
	ret = drm_panel_of_backlight(&ctx->panel);
	if (ret)
		return dev_err_probe(dev, ret, "backlight\n");
	drm_panel_add(&ctx->panel);

	dsi->lanes = ctx->desc->lanes;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = ctx->desc->mode_flags;
	mipi_dsi_set_drvdata(dsi, ctx);

	ret = mipi_dsi_attach(dsi);
	if (ret) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "dsi attach\n");
	}
	return 0;
}

static void icnl9951r_remove(struct mipi_dsi_device *dsi)
{
	struct icnl9951r *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id icnl9951r_of_match[] = {
	{ .compatible = "chipone,icnl9951r-jt101", .data = &jt101_desc },
	{ }
};
MODULE_DEVICE_TABLE(of, icnl9951r_of_match);

static struct mipi_dsi_driver icnl9951r_driver = {
	.probe = icnl9951r_probe,
	.remove = icnl9951r_remove,
	.driver = {
		.name = "panel-chipone-icnl9951r",
		.of_match_table = icnl9951r_of_match,
	},
};
module_mipi_dsi_driver(icnl9951r_driver);

MODULE_DESCRIPTION("Chipone ICNL9951R MIPI DSI panel driver");
MODULE_LICENSE("Dual MIT/GPL");
