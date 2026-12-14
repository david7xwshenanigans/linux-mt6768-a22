// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung S6E3FC3 HD+ (720x1600) Command-Mode AMOLED DSI Panel Driver
 * for Samsung Galaxy A22 (SM-A225F / MT6768).
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <video/mipi_display.h>

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

struct s6e3fc3_a22_panel {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct regulator *vddi;
	struct regulator *vci;
	struct gpio_desc *reset_gpio;
};

static inline struct s6e3fc3_a22_panel *
to_s6e3fc3_a22_panel(struct drm_panel *panel)
{
	return container_of(panel, struct s6e3fc3_a22_panel, panel);
}

static void s6e3fc3_a22_reset(struct s6e3fc3_a22_panel *ctx)
{
	if (!ctx->reset_gpio)
		return;

	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(15000, 16000);
}

static int s6e3fc3_a22_set_brightness(struct mipi_dsi_device *dsi, u16 level)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = dsi };
	u8 bl[3] = { 0x51, (level >> 8) & 0x03, level & 0xff };

	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x60, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x53, 0x20);
	mipi_dsi_dcs_write_buffer_multi(&dsi_ctx, bl, sizeof(bl));
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb5, 0x19);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x55, 0x00);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf7, 0x0f);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);

	return dsi_ctx.accum_err;
}

static int s6e3fc3_a22_on(struct mipi_dsi_device *dsi)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = dsi };

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	mipi_dsi_usleep_range(&dsi_ctx, 10000, 11000);
	mipi_dsi_dcs_exit_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_usleep_range(&dsi_ctx, 30000, 31000);

	/* FFC 1177 Mbps REVB tuning */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0x2a, 0xc5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xc5, 0x0d, 0x10, 0x80, 0x05);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0x3e, 0xc5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xc5, 0x3c, 0xd0);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf7, 0x0f);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0xa5, 0xa5);

	/* REVB core panel initialization sequence */
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf2,
				     0x00, 0x02, 0xb4, 0x90, 0x50, 0x00, 0x0c, 0x00,
				     0x4c, 0x39, 0x80, 0x39, 0x80, 0x0c, 0x03, 0x98,
				     0x36, 0xd0, 0x0c, 0x00, 0x04, 0x10, 0x00, 0x10,
				     0x26, 0xa8, 0x10, 0x00, 0x10, 0x10, 0x34, 0xd0,
				     0x00, 0x40, 0x30, 0xc8, 0x00, 0xc8, 0x00, 0x00,
				     0xce);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf7, 0x0f);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, MIPI_DCS_SET_COLUMN_ADDRESS,
				     0x00, 0x00, 0x02, 0xcf);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, MIPI_DCS_SET_PAGE_ADDRESS,
				     0x00, 0x00, 0x06, 0x3f);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xcc, 0x5c, 0x51);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x03, 0xb3, 0x65);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x65,
				     0x55, 0x00, 0xb0, 0x51, 0x66, 0x98, 0x15, 0x55,
				     0x55, 0x55, 0x08, 0xf1, 0xc6, 0x48, 0x40, 0x00,
				     0x20, 0x10);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0x27, 0xf2);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf2, 0x00);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0x09, 0xb5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb5, 0x00, 0x00, 0x60);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x01, 0x90, 0x62);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x62,
				     0x0a, 0x08, 0xd8, 0xd8, 0xc0, 0xc0);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0xf3, 0x63);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x63,
				     0x09, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x01, 0x13, 0x63);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x63,
				     0x09, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0x2d, 0x64);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x64,
				     0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xb0, 0x00, 0x4d, 0x64);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x64,
				     0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf7, 0x0f);
	mipi_dsi_dcs_set_tear_on_multi(&dsi_ctx, MIPI_DSI_DCS_TEAR_MODE_VBLANK);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xfc, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0xf0, 0xa5, 0xa5);

	if (dsi_ctx.accum_err)
		return dsi_ctx.accum_err;

	s6e3fc3_a22_set_brightness(dsi, 0x0280);

	mipi_dsi_usleep_range(&dsi_ctx, 90000, 91000);
	mipi_dsi_dcs_set_display_on_multi(&dsi_ctx);

	return dsi_ctx.accum_err;
}

static int s6e3fc3_a22_prepare(struct drm_panel *panel)
{
	struct s6e3fc3_a22_panel *ctx = to_s6e3fc3_a22_panel(panel);
	int ret;

	if (ctx->vddi) {
		ret = regulator_enable(ctx->vddi);
		if (ret)
			return ret;
		usleep_range(2000, 3000);
	}

	if (ctx->vci) {
		ret = regulator_enable(ctx->vci);
		if (ret)
			goto err_vddi;
		usleep_range(5000, 6000);
	}

	s6e3fc3_a22_reset(ctx);

	ret = s6e3fc3_a22_on(ctx->dsi);
	if (ret < 0)
		goto err_vci;

	return 0;

err_vci:
	if (ctx->reset_gpio)
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	if (ctx->vci)
		regulator_disable(ctx->vci);
err_vddi:
	if (ctx->vddi)
		regulator_disable(ctx->vddi);
	return ret;
}

static int s6e3fc3_a22_unprepare(struct drm_panel *panel)
{
	struct s6e3fc3_a22_panel *ctx = to_s6e3fc3_a22_panel(panel);

	if (ctx->reset_gpio) {
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		usleep_range(5000, 6000);
	}

	usleep_range(3000, 4000);
	if (ctx->vci) {
		regulator_disable(ctx->vci);
		usleep_range(5000, 6000);
	}
	if (ctx->vddi) {
		regulator_disable(ctx->vddi);
		usleep_range(5000, 6000);
	}

	return 0;
}

static int s6e3fc3_a22_disable(struct drm_panel *panel)
{
	struct s6e3fc3_a22_panel *ctx = to_s6e3fc3_a22_panel(panel);
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 20);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 120);

	return dsi_ctx.accum_err;
}

static const struct drm_display_mode s6e3fc3_a22_mode = {
	.clock = (720 + 30 + 10 + 14) * (1600 + 5 + 2 + 12) * 60 / 1000,
	.hdisplay = 720,
	.hsync_start = 720 + 30,
	.hsync_end = 720 + 30 + 10,
	.htotal = 720 + 30 + 10 + 14,
	.vdisplay = 1600,
	.vsync_start = 1600 + 5,
	.vsync_end = 1600 + 5 + 2,
	.vtotal = 1600 + 5 + 2 + 12,
	.width_mm = 67,
	.height_mm = 148,
};

static int s6e3fc3_a22_get_modes(struct drm_panel *panel,
				 struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &s6e3fc3_a22_mode);
	if (!mode)
		return -ENOMEM;

	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;
	drm_mode_probed_add(connector, mode);

	return 1;
}

static const struct drm_panel_funcs s6e3fc3_a22_funcs = {
	.prepare = s6e3fc3_a22_prepare,
	.unprepare = s6e3fc3_a22_unprepare,
	.disable = s6e3fc3_a22_disable,
	.get_modes = s6e3fc3_a22_get_modes,
};

static int s6e3fc3_a22_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);
	u16 brightness = backlight_get_brightness(bl);

	if (brightness < 2)
		brightness = 2;

	return s6e3fc3_a22_set_brightness(dsi, brightness);
}

static const struct backlight_ops s6e3fc3_a22_bl_ops = {
	.update_status = s6e3fc3_a22_bl_update_status,
};

static struct backlight_device *
s6e3fc3_a22_create_backlight(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 0x0280,
		.max_brightness = 0x03ff,
	};

	return devm_backlight_device_register(dev, dev_name(dev), dev, dsi,
					      &s6e3fc3_a22_bl_ops, &props);
}

static int s6e3fc3_a22_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct s6e3fc3_a22_panel *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct s6e3fc3_a22_panel, panel,
				   &s6e3fc3_a22_funcs,
				   DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	ctx->vddi = devm_regulator_get_optional(dev, "vddi");
	if (IS_ERR(ctx->vddi)) {
		if (PTR_ERR(ctx->vddi) == -ENODEV)
			ctx->vddi = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(ctx->vddi),
					     "Failed to get vddi supply\n");
	}

	ctx->vci = devm_regulator_get_optional(dev, "vci");
	if (IS_ERR(ctx->vci)) {
		if (PTR_ERR(ctx->vci) == -ENODEV)
			ctx->vci = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(ctx->vci),
					     "Failed to get vci supply\n");
	}

	ctx->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "Failed to get reset-gpios\n");

	ctx->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_LPM;
	dsi->hs_rate = 1177000000;

	ctx->panel.prepare_prev_first = true;

	ctx->panel.backlight = s6e3fc3_a22_create_backlight(dsi);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to create backlight\n");

	ret = devm_drm_panel_add(dev, &ctx->panel);
	if (ret)
		return ret;

	ret = devm_mipi_dsi_attach(dev, dsi);
	if (ret < 0) {
		dev_err(dev, "Failed to attach to DSI host: %d\n", ret);
		return ret;
	}

	dev_info(dev, "Samsung S6E3FC3 A22 720x1600 CMD-mode OLED panel probed\n");
	return 0;
}

static const struct of_device_id s6e3fc3_a22_of_match[] = {
	{ .compatible = "samsung,s6e3fc3-a22" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, s6e3fc3_a22_of_match);

static struct mipi_dsi_driver s6e3fc3_a22_driver = {
	.probe = s6e3fc3_a22_probe,
	.driver = {
		.name = "panel-samsung-s6e3fc3-a22",
		.of_match_table = s6e3fc3_a22_of_match,
	},
};
module_mipi_dsi_driver(s6e3fc3_a22_driver);

MODULE_AUTHOR("Zears14");
MODULE_DESCRIPTION("DRM driver for Samsung S6E3FC3 A22 command-mode OLED panel");
MODULE_LICENSE("GPL");
