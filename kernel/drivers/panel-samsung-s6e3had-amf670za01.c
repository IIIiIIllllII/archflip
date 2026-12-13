// SPDX-License-Identifier: GPL-2.0-only
/* Samsung Galaxy Z Flip3 main AMOLED panel (S6E3HAD / AMF670ZA01). */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_connector.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#include <video/mipi_display.h>

struct amf670za01 {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_dsc_config dsc;
	struct regulator_bulk_data supplies[3];
	struct gpio_desc *reset;
	/* Serialize backlight writes with the power and command sequences. */
	struct mutex lock;
	unsigned int num_enabled;
	bool awake;
};

static const struct drm_display_mode amf670za01_mode = {
	.clock = (1164 * 2712 * 120 + 500) / 1000,
	.hdisplay = 1080,
	.hsync_start = 1080 + 28,
	.hsync_end = 1080 + 28 + 28,
	.htotal = 1080 + 28 + 28 + 28,
	.vdisplay = 2640,
	.vsync_start = 2640 + 16,
	.vsync_end = 2640 + 16 + 28,
	.vtotal = 2640 + 16 + 28 + 28,
	.width_mm = 64,
	.height_mm = 158,
	.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
};

/* fhd120hs PPS, including the panel's rate-control thresholds and ranges. */
static const struct drm_dsc_config amf670za01_dsc = {
	.dsc_version_major = 1,
	.dsc_version_minor = 1,
	.line_buf_depth = 9,
	.bits_per_component = 8,
	.bits_per_pixel = 8 << 4,
	.convert_rgb = true,
	.block_pred_enable = true,
	.pic_width = 1080,
	.pic_height = 2640,
	.slice_count = 2,
	.slice_width = 540,
	.slice_height = 40,
	.slice_chunk_size = 540,
	.initial_xmit_delay = 512,
	.initial_dec_delay = 526,
	.initial_scale_value = 32,
	.scale_increment_interval = 989,
	.scale_decrement_interval = 7,
	.first_line_bpg_offset = 12,
	.nfl_bpg_offset = 631,
	.slice_bpg_offset = 651,
	.initial_offset = 6144,
	.final_offset = 4336,
	.flatness_min_qp = 3,
	.flatness_max_qp = 12,
	.rc_model_size = 8192,
	.rc_edge_factor = 6,
	.rc_quant_incr_limit0 = 11,
	.rc_quant_incr_limit1 = 11,
	.rc_tgt_offset_high = 3,
	.rc_tgt_offset_low = 3,
	.rc_buf_thresh = {
		14, 28, 42, 56, 70, 84, 98, 105, 112, 119, 121, 123, 125, 126,
	},
	/* BPG offsets use the six-bit two's-complement PPS encoding. */
	.rc_range_params = {
		{ 0, 4, 2 },   { 0, 4, 0 },   { 1, 5, 0 },   { 1, 6, 62 },
		{ 3, 7, 60 },  { 3, 7, 58 },  { 3, 7, 56 },  { 3, 8, 56 },
		{ 3, 9, 56 },  { 3, 10, 54 }, { 5, 11, 54 }, { 5, 12, 52 },
		{ 5, 13, 52 }, { 7, 13, 52 }, { 13, 15, 52 },
	},
	.mux_word_size = DSC_MUX_WORD_SIZE_8_10_BPC,
	.rc_bits = (512 + 526) * 8,
};

struct amf670za01_cmd {
	u8 type;
	u8 delay_ms;
	u8 len;
	u8 data[11];
};

#define GEN_DELAY(ms, ...) \
	{ .type = MIPI_DSI_GENERIC_LONG_WRITE, .delay_ms = (ms), \
	  .len = sizeof((u8[]){ __VA_ARGS__ }), .data = { __VA_ARGS__ } }
#define GEN(...) GEN_DELAY(0, __VA_ARGS__)
#define DCS(cmd, ms) \
	{ .type = MIPI_DSI_DCS_SHORT_WRITE, .delay_ms = (ms), \
	  .len = 1, .data = { (cmd) } }

/* fhd120hs on-command, in low-power mode. */
static const struct amf670za01_cmd amf670za01_init[] = {
	GEN(0x9f, 0xa5, 0xa5),
	GEN(0xf0, 0x5a, 0x5a),
	GEN(0xfc, 0x5a, 0x5a),
	GEN(0xf1, 0x5a, 0x5a),
	GEN(0xd0, 0x08),
	GEN(0xb0, 0x00, 0x43, 0xd7),
	GEN(0xd7, 0x40),
	GEN(0xb0, 0x00, 0x47, 0xd7),
	GEN(0xd7, 0x40),
	GEN(0xfe, 0xb0),
	GEN(0xfe, 0x30),
	GEN(0xb0, 0x00, 0x04, 0xc5),
	GEN(0xc5, 0x40, 0x6a, 0x42, 0x9a, 0x26, 0x52, 0x25, 0x94),
	GEN(0xc5, 0x02, 0x80),
	GEN(0xb0, 0x00, 0x0b, 0xc1),
	GEN(0xc1, 0xc9),
	GEN(0xb0, 0x00, 0x59, 0xf2),
	GEN(0xf2, 0x3a, 0x3a, 0x26, 0x26),
	GEN_DELAY(2, 0xf1, 0xa5, 0xa5),
	DCS(MIPI_DCS_EXIT_SLEEP_MODE, 110),
	{ .type = MIPI_DSI_COMPRESSION_MODE },
	{ .type = MIPI_DSI_PICTURE_PARAMETER_SET },
	GEN(0x35, 0x00),
	GEN(0xb0, 0x00, 0x2c, 0xf4),
	GEN(0xf4, 0x18),
	GEN(0xb0, 0x00, 0x01, 0xed),
	GEN(0xed, 0x40, 0x20),
	GEN(0x2a, 0x00, 0x00, 0x04, 0x37),
	GEN(0x2b, 0x00, 0x00, 0x0a, 0x4f),
	GEN(0xb9, 0x09, 0x0a, 0x70, 0x00, 0x18),
	GEN(0xb9, 0x00),
	GEN(0xb0, 0x00, 0x0d, 0xb9),
	GEN(0xb9, 0xb1, 0x21),
	GEN(0xb0, 0x00, 0x18, 0xb9),
	GEN(0xb9, 0x0f),
	GEN(0xb0, 0x00, 0xa6, 0xc7),
	GEN(0xc7, 0x09, 0xa8, 0x09, 0xa8, 0x01, 0xad, 0x01, 0xad, 0x01, 0xad),
	GEN(0xb0, 0x00, 0x68, 0xc7),
	GEN(0xc7, 0x00, 0x90, 0x29, 0x15, 0x07, 0xff, 0xff, 0xf0),
	GEN(0xb0, 0x00, 0x06, 0xbd),
	GEN(0xbd, 0x08, 0x00, 0x14, 0x00, 0x01),
	GEN(0xbd, 0x01),
	GEN(0xb0, 0x00, 0x17, 0xbd),
	GEN(0xbd, 0x40),
	GEN(0xb0, 0x00, 0x03, 0xf2),
	GEN(0xf2, 0x00),
	GEN(0xb0, 0x00, 0x06, 0xf2),
	GEN(0xf2, 0x00, 0x10),
	GEN(0xb0, 0x00, 0x0d, 0xf2),
	GEN(0xf2, 0x00, 0x10),
	GEN(0xb0, 0x00, 0x44, 0xf2),
	GEN(0xf2, 0x00),
	GEN(0x60, 0x00, 0x00),
	GEN(0xb0, 0x00, 0x34, 0x6a),
	GEN(0x6a, 0x00),
	GEN(0xf7, 0x0f),
	GEN(0xb0, 0x00, 0x3e, 0x91),
	GEN(0x91, 0x02),
	GEN(0xb0, 0x00, 0x67, 0x91),
	GEN(0x91, 0x81),
	GEN(0xb0, 0x00, 0x0d, 0xc2),
	GEN(0xc2, 0x01),
	GEN(0xf7, 0x0f),
	GEN(0xe7, 0x2c),
	GEN(0xb0, 0x00, 0x0c, 0xc2),
	GEN(0xc2, 0x60),
	GEN(0x53, 0x28),
	GEN(0xb0, 0x00, 0x11, 0xc2),
	GEN(0xc2, 0x16),
	GEN(0x51, 0x07, 0xff),
	GEN(0xf7, 0x0f),
	GEN(0xfc, 0xa5, 0xa5),
	GEN(0xf0, 0xa5, 0xa5),
	GEN(0x9f, 0x5a, 0x5a),
};

/* Samsung display_on_tx_cmds_revD. */
static const struct amf670za01_cmd amf670za01_on[] = {
	GEN(0xf0, 0x5a, 0x5a),
	GEN(0x9f, 0xa5, 0xa5),
	GEN(0xfc, 0x5a, 0x5a),
	DCS(MIPI_DCS_SET_DISPLAY_ON, 20),
	GEN(0xb0, 0x00, 0x0d, 0xc2),
	GEN(0xc2, 0x18),
	GEN(0xf7, 0x0f),
	GEN(0xfc, 0xa5, 0xa5),
	GEN(0x9f, 0x5a, 0x5a),
	GEN(0xf0, 0xa5, 0xa5),
};

/* fhd120hs off-command, in high-speed mode. */
static const struct amf670za01_cmd amf670za01_off[] = {
	GEN(0x9f, 0xa5, 0xa5),
	DCS(MIPI_DCS_SET_DISPLAY_OFF, 0),
	DCS(MIPI_DCS_ENTER_SLEEP_MODE, 0),
	GEN_DELAY(120, 0x9f, 0x5a, 0x5a),
};

static ssize_t amf670za01_transfer(struct mipi_dsi_device *dsi,
				   const struct amf670za01_cmd *cmd)
{
	struct drm_dsc_picture_parameter_set pps;
	struct mipi_dsi_msg msg = {
		.channel = dsi->channel,
		.type = MIPI_DSI_GENERIC_LONG_WRITE,
		.flags = dsi->mode_flags & MIPI_DSI_MODE_LPM ? MIPI_DSI_MSG_USE_LPM : 0,
		.tx_buf = cmd->data,
		.tx_len = cmd->len,
	};

	switch (cmd->type) {
	case MIPI_DSI_GENERIC_LONG_WRITE:
		/* The panel uses long packets even for two-byte payloads. */
		if (!dsi->host->ops || !dsi->host->ops->transfer)
			return -EOPNOTSUPP;
		return dsi->host->ops->transfer(dsi->host, &msg);
	case MIPI_DSI_DCS_SHORT_WRITE:
		return mipi_dsi_dcs_write_buffer(dsi, cmd->data, cmd->len);
	case MIPI_DSI_COMPRESSION_MODE:
		return mipi_dsi_compression_mode(dsi, true);
	case MIPI_DSI_PICTURE_PARAMETER_SET:
		/* The packer zeros the reserved tail of the full 128-byte PPS. */
		drm_dsc_pps_payload_pack(&pps, dsi->dsc);
		return mipi_dsi_picture_parameter_set(dsi, &pps);
	default:
		return -EINVAL;
	}
}

static int amf670za01_run(struct mipi_dsi_device *dsi,
			  const struct amf670za01_cmd *cmds, size_t count,
			  bool best_effort)
{
	int err = 0;
	size_t i;

	for (i = 0; i < count; i++) {
		ssize_t ret = amf670za01_transfer(dsi, &cmds[i]);

		if (ret < 0) {
			dev_err(&dsi->dev, "DSI packet %zu (type %#x) failed: %zd\n",
				i + 1, cmds[i].type, ret);
			if (!best_effort)
				return ret;
			if (!err)
				err = ret;
		}
		if (cmds[i].delay_ms)
			fsleep(cmds[i].delay_ms * 1000);
	}

	return err;
}

static int amf670za01_power_off(struct amf670za01 *ctx)
{
	int ret;

	gpiod_set_value_cansleep(ctx->reset, 1);
	ctx->awake = false;
	while (ctx->num_enabled) {
		struct regulator_bulk_data *rail = &ctx->supplies[ctx->num_enabled - 1];

		ret = regulator_disable(rail->consumer);
		if (ret) {
			dev_err(&ctx->dsi->dev, "Failed to disable %s: %d\n", rail->supply, ret);
			return ret;
		}
		ctx->num_enabled--;
	}

	return 0;
}

static int amf670za01_prepare(struct drm_panel *panel)
{
	struct amf670za01 *ctx = container_of(panel, struct amf670za01, panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	int ret;

	mutex_lock(&ctx->lock);
	while (ctx->num_enabled < ARRAY_SIZE(ctx->supplies)) {
		struct regulator_bulk_data *rail = &ctx->supplies[ctx->num_enabled];

		ret = regulator_enable(rail->consumer);
		if (ret) {
			dev_err(panel->dev, "Failed to enable %s: %d\n", rail->supply, ret);
			goto power_off;
		}
		ctx->num_enabled++;
	}

	/* VCI post-on delay, followed by reset release and the 10 ms wait. */
	usleep_range(11000, 12000);
	gpiod_set_value_cansleep(ctx->reset, 0);
	usleep_range(10000, 11000);

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	ret = amf670za01_run(dsi, amf670za01_init, ARRAY_SIZE(amf670za01_init), false);
	if (!ret)
		ret = amf670za01_run(dsi, amf670za01_on, ARRAY_SIZE(amf670za01_on), false);
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	if (ret)
		goto power_off;

	{
		u8 pwr = 0, sig = 0;
		int r1 = mipi_dsi_dcs_read(dsi, 0x0a, &pwr, 1);
		int r2 = mipi_dsi_dcs_read(dsi, 0x0e, &sig, 1);

		dev_info(&dsi->dev, "after init: reg0a=%#02x (%d) reg0e=%#02x (%d)\n",
			 pwr, r1, sig, r2);
	}

	ctx->awake = true;
	mutex_unlock(&ctx->lock);
	return 0;

power_off:
	amf670za01_power_off(ctx);
	mutex_unlock(&ctx->lock);
	return ret;
}

static int amf670za01_unprepare(struct drm_panel *panel)
{
	struct amf670za01 *ctx = container_of(panel, struct amf670za01, panel);
	int ret;

	mutex_lock(&ctx->lock);
	if (ctx->awake)
		amf670za01_run(ctx->dsi, amf670za01_off, ARRAY_SIZE(amf670za01_off), true);
	ret = amf670za01_power_off(ctx);
	mutex_unlock(&ctx->lock);

	return ret;
}

static int amf670za01_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &amf670za01_mode);
	if (!mode)
		return -ENOMEM;

	drm_mode_set_name(mode);
	drm_mode_probed_add(connector, mode);
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;

	return 1;
}

static const struct drm_panel_funcs amf670za01_panel_funcs = {
	.prepare = amf670za01_prepare,
	.unprepare = amf670za01_unprepare,
	.get_modes = amf670za01_get_modes,
};

static int amf670za01_update_status(struct backlight_device *bl)
{
	struct amf670za01 *ctx = bl_get_data(bl);
	u16 brightness = backlight_get_brightness(bl);
	const struct amf670za01_cmd cmds[] = {
		GEN(0xf0, 0x5a, 0x5a),
		GEN(0x51, (brightness >> 8) & 0xff, brightness & 0xff),
		GEN(0xf7, 0x0f),
		GEN(0xf0, 0xa5, 0xa5),
	};
	int ret = 0;

	mutex_lock(&ctx->lock);
	if (ctx->awake)
		ret = amf670za01_run(ctx->dsi, cmds, ARRAY_SIZE(cmds), false);
	mutex_unlock(&ctx->lock);

	return ret;
}

static const struct backlight_ops amf670za01_bl_ops = {
	.update_status = amf670za01_update_status,
};

static int amf670za01_probe(struct mipi_dsi_device *dsi)
{
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 0x07ff,
		.max_brightness = 0x07ff,
	};
	struct device *dev = &dsi->dev;
	struct amf670za01 *ctx;
	unsigned int i;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->dsi = dsi;
	mutex_init(&ctx->lock);
	mipi_dsi_set_drvdata(dsi, ctx);
	ctx->supplies[0].supply = "vdd3";
	ctx->supplies[1].supply = "vddr";
	ctx->supplies[2].supply = "vci";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to get panel supplies\n");

	for (i = 0; i < ARRAY_SIZE(ctx->supplies); i++) {
		ret = regulator_set_load(ctx->supplies[i].consumer, 100000);
		if (ret < 0)
			return dev_err_probe(dev, ret, "Failed to set load on %s\n",
					     ctx->supplies[i].supply);
	}

	ctx->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset))
		return dev_err_probe(dev, PTR_ERR(ctx->reset), "Failed to get reset GPIO\n");

	ctx->dsc = amf670za01_dsc;
	dsi->dsc = &ctx->dsc;
	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->slice_per_pkt = 1;
	dsi->mode_flags = MIPI_DSI_CLOCK_NON_CONTINUOUS;

	drm_panel_init(&ctx->panel, dev, &amf670za01_panel_funcs, DRM_MODE_CONNECTOR_DSI);
	ctx->panel.prepare_prev_first = true;
	ctx->panel.backlight = devm_backlight_device_register(dev, dev_name(dev), dev, ctx,
							      &amf670za01_bl_ops, &props);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight), "Failed to get backlight\n");

	drm_panel_add(&ctx->panel);
	ret = mipi_dsi_attach(dsi);
	if (ret) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "Failed to attach DSI device\n");
	}

	return 0;
}

static void amf670za01_shutdown(struct mipi_dsi_device *dsi)
{
	struct amf670za01 *ctx = mipi_dsi_get_drvdata(dsi);

	if (ctx->panel.enabled)
		drm_panel_disable(&ctx->panel);
	if (ctx->panel.prepared)
		drm_panel_unprepare(&ctx->panel);
}

static void amf670za01_remove(struct mipi_dsi_device *dsi)
{
	struct amf670za01 *ctx = mipi_dsi_get_drvdata(dsi);

	amf670za01_shutdown(dsi);
	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id amf670za01_of_match[] = {
	{ .compatible = "samsung,s6e3had-amf670za01" },
	{ }
};
MODULE_DEVICE_TABLE(of, amf670za01_of_match);

static struct mipi_dsi_driver amf670za01_driver = {
	.probe = amf670za01_probe,
	.remove = amf670za01_remove,
	.shutdown = amf670za01_shutdown,
	.driver = {
		.name = "panel-samsung-s6e3had-amf670za01",
		.of_match_table = amf670za01_of_match,
	},
};
module_mipi_dsi_driver(amf670za01_driver);

MODULE_DESCRIPTION("Samsung S6E3HAD AMF670ZA01 command-mode AMOLED panel");
MODULE_LICENSE("GPL");
