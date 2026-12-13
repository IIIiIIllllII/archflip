// SPDX-License-Identifier: GPL-2.0-or-later
/* Samsung S2DOS05 display PMIC regulator driver */

#include <linux/bits.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>

#define S2DOS05_REG_DEV_ID	0x00
#define S2DOS05_REG_EN		0x03
#define S2DOS05_REG_LDO1_CFG	0x04
#define S2DOS05_REG_LDO2_CFG	0x05
#define S2DOS05_REG_LDO3_CFG	0x06
#define S2DOS05_REG_LDO4_CFG	0x07
#define S2DOS05_REG_BUCK_VOUT	0x09

static const struct regulator_ops s2dos05_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.is_enabled = regulator_is_enabled_regmap,
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
};

#define S2DOS05_RAIL(_name, _id, _reg, _mask, _min, _step, _time) {	\
	.name = #_name,							\
	.of_match = of_match_ptr(#_name),				\
	.regulators_node = of_match_ptr("regulators"),			\
	.id = _id,							\
	.ops = &s2dos05_ops,						\
	.type = REGULATOR_VOLTAGE,					\
	.owner = THIS_MODULE,						\
	.min_uV = _min,							\
	.uV_step = _step,						\
	.n_voltages = (_mask) + 1,					\
	.vsel_reg = _reg,						\
	.vsel_mask = _mask,						\
	.enable_reg = S2DOS05_REG_EN,					\
	.enable_mask = BIT(_id),					\
	.enable_time = _time,						\
}

static const struct regulator_desc s2dos05_regulators[] = {
	S2DOS05_RAIL(ldo1, 0, S2DOS05_REG_LDO1_CFG, 0x7f, 1500000, 25000, 50),
	S2DOS05_RAIL(ldo2, 1, S2DOS05_REG_LDO2_CFG, 0x7f, 1500000, 25000, 50),
	S2DOS05_RAIL(ldo3, 2, S2DOS05_REG_LDO3_CFG, 0x7f, 2700000, 25000, 50),
	S2DOS05_RAIL(ldo4, 3, S2DOS05_REG_LDO4_CFG, 0x7f, 2700000, 25000, 50),
	S2DOS05_RAIL(buck1, 4, S2DOS05_REG_BUCK_VOUT, 0xff, 506250, 6250, 350),
};

static const struct regmap_config s2dos05_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = S2DOS05_REG_BUCK_VOUT,
};

static void s2dos05_regmap_exit(void *data)
{
	regmap_exit(data);
}

static int s2dos05_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct regulator_config config = { .dev = dev };
	unsigned int id, i;
	int ret;

	config.regmap = regmap_init_i2c(client, &s2dos05_regmap_config);
	if (IS_ERR(config.regmap))
		return dev_err_probe(dev, PTR_ERR(config.regmap),
				     "Failed to initialize regmap\n");

	ret = devm_add_action_or_reset(dev, s2dos05_regmap_exit, config.regmap);
	if (ret)
		return ret;

	ret = regmap_read(config.regmap, S2DOS05_REG_DEV_ID, &id);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read device ID\n");
	dev_info(dev, "Device ID 0x%02x\n", id);

	for (i = 0; i < ARRAY_SIZE(s2dos05_regulators); i++) {
		const struct regulator_desc *desc = &s2dos05_regulators[i];
		struct regulator_dev *rdev;

		rdev = devm_regulator_register(dev, desc, &config);
		if (IS_ERR(rdev))
			return dev_err_probe(dev, PTR_ERR(rdev),
					     "Failed to register %s\n", desc->name);
	}

	return 0;
}

static const struct of_device_id s2dos05_of_match[] = {
	{ .compatible = "samsung,s2dos05" },
	{ }
};
MODULE_DEVICE_TABLE(of, s2dos05_of_match);

static struct i2c_driver s2dos05_driver = {
	.driver = {
		.name = "s2dos05-regulator",
		.of_match_table = s2dos05_of_match,
	},
	.probe = s2dos05_probe,
};
module_i2c_driver(s2dos05_driver);

MODULE_DESCRIPTION("Samsung S2DOS05 regulator driver");
MODULE_LICENSE("GPL");
