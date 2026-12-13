// SPDX-License-Identifier: GPL-2.0-only
/* Samsung S6E36W3 (AMB190ZB01) Galaxy Z Flip3 cover panel */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <video/mipi_display.h>

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

struct s6e36w3 {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct regulator_bulk_data supplies[2];
	struct gpio_desc *reset;
	struct mutex lock; /* Serializes brightness writes with power transitions. */
	bool active;
};

static inline struct s6e36w3 *to_s6e36w3(struct drm_panel *panel)
{
	return container_of(panel, struct s6e36w3, panel);
}

/* The panel expects a generic long packet even for two-byte writes. */
static int s6e36w3_gen_long_write(struct mipi_dsi_device *dsi,
				  const u8 *data, size_t len)
{
	struct mipi_dsi_msg msg = {
		.channel = dsi->channel,
		.type = MIPI_DSI_GENERIC_LONG_WRITE,
		.flags = (dsi->mode_flags & MIPI_DSI_MODE_LPM) ? MIPI_DSI_MSG_USE_LPM : 0,
		.tx_buf = data,
		.tx_len = len,
	};
	ssize_t ret;

	ret = dsi->host->ops->transfer(dsi->host, &msg);
	if (ret < 0)
		return ret;

	return ret < len ? -EIO : 0;
}

#define s6e36w3_write_seq(dsi, seq...)					\
	do {								\
		static const u8 data[] = { seq };			\
		int err = s6e36w3_gen_long_write(dsi, data, sizeof(data)); \
									\
		if (err)						\
			return err;					\
	} while (0)

static int s6e36w3_on(struct mipi_dsi_device *dsi)
{
	int ret;

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	s6e36w3_write_seq(dsi, 0xf0, 0x5a, 0x5a);

	ret = mipi_dsi_dcs_exit_sleep_mode(dsi);
	if (ret < 0)
		return ret;
	msleep(20);

	s6e36w3_write_seq(dsi, 0x35, 0x00);
	s6e36w3_write_seq(dsi, 0x2a, 0x00, 0x00, 0x01, 0x03);
	s6e36w3_write_seq(dsi, 0x2b, 0x00, 0x00, 0x01, 0xff);
	s6e36w3_write_seq(dsi, 0xb0, 0x1f, 0xb5);
	s6e36w3_write_seq(dsi, 0xb5, 0x00, 0x00);
	s6e36w3_write_seq(dsi, 0xf6, 0x16);
	s6e36w3_write_seq(dsi, 0xfd, 0x88, 0x05, 0x3e, 0x80, 0x0a, 0x00, 0xec,
			  0x25, 0x00, 0x00, 0x0a, 0xaa, 0x44, 0xd0);
	s6e36w3_write_seq(dsi, 0x53, 0x20);
	s6e36w3_write_seq(dsi, 0xb5, 0x19, 0xcd, 0x0a);
	s6e36w3_write_seq(dsi, 0x51, 0xff);
	s6e36w3_write_seq(dsi, 0xf7, 0x03);
	s6e36w3_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	ret = mipi_dsi_dcs_set_display_on(dsi);
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	return ret;
}

static int s6e36w3_prepare(struct drm_panel *panel)
{
	struct s6e36w3 *ctx = to_s6e36w3(panel);
	int ret;

	mutex_lock(&ctx->lock);
	ret = regulator_enable(ctx->supplies[0].consumer);
	if (ret)
		goto unlock;

	ret = regulator_enable(ctx->supplies[1].consumer);
	if (ret) {
		regulator_disable(ctx->supplies[0].consumer);
		goto unlock;
	}
	usleep_range(10000, 11000);

	gpiod_set_value_cansleep(ctx->reset, 1);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(ctx->reset, 0);
	usleep_range(5000, 6000);

	ret = s6e36w3_on(ctx->dsi);
	if (ret) {
		dev_err(panel->dev, "Panel initialization failed: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset, 1);
		regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	} else {
		u8 pwr = 0, sig = 0;
		int r1 = mipi_dsi_dcs_read(ctx->dsi, 0x0a, &pwr, 1);
		int r2 = mipi_dsi_dcs_read(ctx->dsi, 0x0e, &sig, 1);

		dev_info(panel->dev, "after init: reg0a=%#02x (%d) reg0e=%#02x (%d)\n",
			 pwr, r1, sig, r2);
		ctx->active = true;
	}

unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static int s6e36w3_unprepare(struct drm_panel *panel)
{
	struct s6e36w3 *ctx = to_s6e36w3(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	int ret;

	mutex_lock(&ctx->lock);
	if (ctx->active) {
		ctx->active = false;
		dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
		ret = mipi_dsi_dcs_set_display_off(dsi);
		if (ret < 0)
			dev_err(panel->dev, "Display off failed: %d\n", ret);

		ret = mipi_dsi_dcs_enter_sleep_mode(dsi);
		if (ret < 0)
			dev_err(panel->dev, "Sleep in failed: %d\n", ret);
		msleep(120);
		gpiod_set_value_cansleep(ctx->reset, 1);
	}
	ret = regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	mutex_unlock(&ctx->lock);

	return ret;
}

static const struct drm_display_mode s6e36w3_mode = {
	.clock = (260 + 40 + 40 + 40) * (512 + 40 + 40 + 40) * 60 / 1000,
	.hdisplay = 260,
	.hsync_start = 260 + 40,
	.hsync_end = 260 + 40 + 40,
	.htotal = 260 + 40 + 40 + 40,
	.vdisplay = 512,
	.vsync_start = 512 + 40,
	.vsync_end = 512 + 40 + 40,
	.vtotal = 512 + 40 + 40 + 40,
	.width_mm = 44,
	.height_mm = 23,
	.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
};

static int s6e36w3_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &s6e36w3_mode);
	if (!mode)
		return -ENOMEM;

	drm_mode_set_name(mode);
	drm_mode_probed_add(connector, mode);
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;

	return 1;
}

static const struct drm_panel_funcs s6e36w3_panel_funcs = {
	.prepare = s6e36w3_prepare,
	.unprepare = s6e36w3_unprepare,
	.get_modes = s6e36w3_get_modes,
};

static int s6e36w3_update_status(struct backlight_device *bl)
{
	struct s6e36w3 *ctx = bl_get_data(bl);
	const u8 unlock[] = { 0xf0, 0x5a, 0x5a };
	const u8 data[] = { 0x51, backlight_get_brightness(bl) };
	const u8 latch[] = { 0xf7, 0x03 };
	const u8 lock[] = { 0xf0, 0xa5, 0xa5 };
	int ret = 0;

	mutex_lock(&ctx->lock);
	if (ctx->active) {
		ret = s6e36w3_gen_long_write(ctx->dsi, unlock, sizeof(unlock));
		if (!ret)
			ret = s6e36w3_gen_long_write(ctx->dsi, data, sizeof(data));
		if (!ret)
			ret = s6e36w3_gen_long_write(ctx->dsi, latch, sizeof(latch));
		if (!ret)
			ret = s6e36w3_gen_long_write(ctx->dsi, lock, sizeof(lock));
	}
	mutex_unlock(&ctx->lock);

	return ret;
}

static const struct backlight_ops s6e36w3_bl_ops = {
	.update_status = s6e36w3_update_status,
};

static int s6e36w3_probe(struct mipi_dsi_device *dsi)
{
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.max_brightness = 255,
		.brightness = 255,
	};
	struct device *dev = &dsi->dev;
	struct s6e36w3 *ctx;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->dsi = dsi;
	mutex_init(&ctx->lock);
	mipi_dsi_set_drvdata(dsi, ctx);

	ctx->supplies[0].supply = "vdd3";
	ctx->supplies[1].supply = "vci";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to get supplies\n");

	ctx->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset))
		return dev_err_probe(dev, PTR_ERR(ctx->reset), "Failed to get reset GPIO\n");

	dsi->lanes = 1;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_CLOCK_NON_CONTINUOUS;

	drm_panel_init(&ctx->panel, dev, &s6e36w3_panel_funcs, DRM_MODE_CONNECTOR_DSI);
	ctx->panel.prepare_prev_first = true;
	ctx->panel.backlight = devm_backlight_device_register(dev, dev_name(dev), dev, ctx,
							      &s6e36w3_bl_ops, &props);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to register backlight\n");

	drm_panel_add(&ctx->panel);
	ret = mipi_dsi_attach(dsi);
	if (ret) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "Failed to attach DSI device\n");
	}

	return 0;
}

static void s6e36w3_remove(struct mipi_dsi_device *dsi)
{
	struct s6e36w3 *ctx = mipi_dsi_get_drvdata(dsi);
	int ret;

	drm_panel_remove(&ctx->panel);
	if (ctx->panel.enabled)
		drm_panel_disable(&ctx->panel);
	if (ctx->panel.prepared)
		drm_panel_unprepare(&ctx->panel);

	ret = mipi_dsi_detach(dsi);
	if (ret)
		dev_err(&dsi->dev, "Failed to detach DSI device: %d\n", ret);
}

static const struct of_device_id s6e36w3_of_match[] = {
	{ .compatible = "samsung,s6e36w3-amb190zb01" },
	{ }
};
MODULE_DEVICE_TABLE(of, s6e36w3_of_match);

static struct mipi_dsi_driver s6e36w3_driver = {
	.probe = s6e36w3_probe,
	.remove = s6e36w3_remove,
	.driver = {
		.name = "panel-samsung-s6e36w3-amb190zb01",
		.of_match_table = s6e36w3_of_match,
	},
};
module_mipi_dsi_driver(s6e36w3_driver);

MODULE_DESCRIPTION("Samsung S6E36W3 AMB190ZB01 cover AMOLED panel");
MODULE_LICENSE("GPL");
