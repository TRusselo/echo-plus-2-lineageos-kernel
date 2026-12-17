/*
 * ams TSL2540 ambient light sensor (IIO, polled)
 *
 * Exposes the visible and IR channel counts and a lux reading. Lux readings
 * adjust the gain automatically (1/2x to 128x) and re-measure when a reading
 * is near full scale or very small.
 *
 * Register map as in the ams datasheet and the Zephyr driver. Amazon's own
 * driver (ams_tsl2540) is not in its source releases.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2.
 */

#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/iio/iio.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>

#include "tsl2540_calc.h"

#define TSL2540_ENABLE		0x80
#define TSL2540_ATIME		0x81
#define TSL2540_PERS		0x8c
#define TSL2540_CFG1		0x90
#define TSL2540_ID		0x92
#define TSL2540_VIS_LOW		0x94
#define TSL2540_CFG2		0x9f
#define TSL2540_CFG3		0xab

#define TSL2540_ENABLE_PON	BIT(0)
#define TSL2540_ENABLE_AEN	BIT(1)
#define TSL2540_ID_VALUE	0xe4
#define TSL2540_ID_MASK		0xfc

/* 36 x 2.81 ms = 101 ms per reading */
#define TSL2540_DEFAULT_ATIME	35
#define TSL2540_DEFAULT_GAIN	3	/* 16x */
#define TSL2540_GAIN_TRIES	4

enum { TSL2540_CH_VIS, TSL2540_CH_IR };

struct tsl2540 {
	struct i2c_client *client;
	struct mutex lock;
	unsigned int atime;
	unsigned int gain;
};

static unsigned int tsl2540_cycle_ms(struct tsl2540 *t)
{
	return (t->atime + 1) * 281 / 100 + 1;
}

static int tsl2540_set_gain(struct tsl2540 *t, unsigned int gain)
{
	int ret;

	ret = i2c_smbus_write_byte_data(t->client, TSL2540_CFG1,
					tsl2540_gain_cfg1[gain]);
	if (ret)
		return ret;
	ret = i2c_smbus_write_byte_data(t->client, TSL2540_CFG2,
					tsl2540_gain_cfg2[gain]);
	if (ret)
		return ret;
	t->gain = gain;
	return 0;
}

/* Visible and IR counts from the last completed integration. */
static int tsl2540_read_counts(struct tsl2540 *t, unsigned int *vis,
			       unsigned int *ir)
{
	u8 buf[4];
	int ret;

	ret = i2c_smbus_read_i2c_block_data(t->client, TSL2540_VIS_LOW,
					    sizeof(buf), buf);
	if (ret < 0)
		return ret;
	if (ret != sizeof(buf))
		return -EIO;
	*vis = buf[0] | (buf[1] << 8);
	*ir = buf[2] | (buf[3] << 8);
	return 0;
}

/* Read with the gain stepped until the visible count is in range. */
static int tsl2540_read_ranged(struct tsl2540 *t, unsigned int *vis,
			       unsigned int *ir)
{
	unsigned int next;
	int i, ret;

	for (i = 0; i < TSL2540_GAIN_TRIES; i++) {
		ret = tsl2540_read_counts(t, vis, ir);
		if (ret)
			return ret;
		next = tsl2540_next_gain(*vis, t->atime, t->gain);
		if (next == t->gain)
			return 0;
		ret = tsl2540_set_gain(t, next);
		if (ret)
			return ret;
		/* The cycle in progress used the old gain: wait out two. */
		msleep(2 * tsl2540_cycle_ms(t));
	}
	return 0;
}

static int tsl2540_read_raw(struct iio_dev *indio_dev,
			    struct iio_chan_spec const *chan,
			    int *val, int *val2, long mask)
{
	struct tsl2540 *t = iio_priv(indio_dev);
	unsigned int vis, ir;
	unsigned long long mlux;
	int ret;

	mutex_lock(&t->lock);
	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		ret = tsl2540_read_counts(t, &vis, &ir);
		if (!ret) {
			*val = chan->address == TSL2540_CH_VIS ? vis : ir;
			ret = IIO_VAL_INT;
		}
		break;
	case IIO_CHAN_INFO_PROCESSED:
		ret = tsl2540_read_ranged(t, &vis, &ir);
		if (!ret) {
			mlux = tsl2540_mlux(vis, t->atime, t->gain);
			*val = (int)(mlux / 1000);
			*val2 = (int)(mlux % 1000) * 1000;
			ret = IIO_VAL_INT_PLUS_MICRO;
		}
		break;
	case IIO_CHAN_INFO_HARDWAREGAIN:
		/* Gain the raw counts were taken at, x 2 (1 = 1/2x) */
		*val = tsl2540_gain_x2[t->gain];
		*val2 = 2;
		ret = IIO_VAL_FRACTIONAL;
		break;
	case IIO_CHAN_INFO_INT_TIME:
		*val = 0;
		*val2 = (t->atime + 1) * 2810;
		ret = IIO_VAL_INT_PLUS_MICRO;
		break;
	default:
		ret = -EINVAL;
	}
	mutex_unlock(&t->lock);
	return ret;
}

static const struct iio_chan_spec tsl2540_channels[] = {
	{
		.type = IIO_LIGHT,
		.info_mask_separate = BIT(IIO_CHAN_INFO_PROCESSED),
	}, {
		.type = IIO_INTENSITY,
		.modified = 1,
		.channel2 = IIO_MOD_LIGHT_BOTH,
		.address = TSL2540_CH_VIS,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
		.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_HARDWAREGAIN) |
					    BIT(IIO_CHAN_INFO_INT_TIME),
	}, {
		.type = IIO_INTENSITY,
		.modified = 1,
		.channel2 = IIO_MOD_LIGHT_IR,
		.address = TSL2540_CH_IR,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
		.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_HARDWAREGAIN) |
					    BIT(IIO_CHAN_INFO_INT_TIME),
	},
};

static const struct iio_info tsl2540_info = {
	.read_raw = tsl2540_read_raw,
	.driver_module = THIS_MODULE,
};

static int tsl2540_power(struct tsl2540 *t, bool on)
{
	return i2c_smbus_write_byte_data(t->client, TSL2540_ENABLE, on ?
			TSL2540_ENABLE_PON | TSL2540_ENABLE_AEN : 0);
}

static int tsl2540_probe(struct i2c_client *client,
			 const struct i2c_device_id *id)
{
	struct iio_dev *indio_dev;
	struct tsl2540 *t;
	int ret;

	ret = i2c_smbus_read_byte_data(client, TSL2540_ID);
	if (ret < 0)
		return ret;
	if ((ret & TSL2540_ID_MASK) != TSL2540_ID_VALUE) {
		dev_err(&client->dev, "unknown chip id 0x%02x\n", ret);
		return -ENODEV;
	}

	indio_dev = devm_iio_device_alloc(&client->dev, sizeof(*t));
	if (!indio_dev)
		return -ENOMEM;
	t = iio_priv(indio_dev);
	t->client = client;
	t->atime = TSL2540_DEFAULT_ATIME;
	mutex_init(&t->lock);
	i2c_set_clientdata(client, indio_dev);

	ret = tsl2540_power(t, false);
	if (!ret)
		ret = i2c_smbus_write_byte_data(client, TSL2540_ATIME, t->atime);
	if (!ret)
		ret = i2c_smbus_write_byte_data(client, TSL2540_PERS, 0);
	if (!ret)
		ret = i2c_smbus_write_byte_data(client, TSL2540_CFG3, 0);
	if (!ret)
		ret = tsl2540_set_gain(t, TSL2540_DEFAULT_GAIN);
	if (!ret)
		ret = tsl2540_power(t, true);
	if (ret)
		return ret;

	indio_dev->dev.parent = &client->dev;
	indio_dev->name = "tsl2540";
	indio_dev->info = &tsl2540_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = tsl2540_channels;
	indio_dev->num_channels = ARRAY_SIZE(tsl2540_channels);

	ret = iio_device_register(indio_dev);
	if (ret)
		tsl2540_power(t, false);
	return ret;
}

static int tsl2540_remove(struct i2c_client *client)
{
	struct iio_dev *indio_dev = i2c_get_clientdata(client);

	iio_device_unregister(indio_dev);
	return tsl2540_power(iio_priv(indio_dev), false);
}

#ifdef CONFIG_PM_SLEEP
static int tsl2540_suspend(struct device *dev)
{
	struct tsl2540 *t = iio_priv(i2c_get_clientdata(to_i2c_client(dev)));

	return tsl2540_power(t, false);
}

static int tsl2540_resume(struct device *dev)
{
	struct tsl2540 *t = iio_priv(i2c_get_clientdata(to_i2c_client(dev)));

	return tsl2540_power(t, true);
}
#endif

static SIMPLE_DEV_PM_OPS(tsl2540_pm_ops, tsl2540_suspend, tsl2540_resume);

static const struct i2c_device_id tsl2540_id[] = {
	{ "tsl2540", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, tsl2540_id);

static const struct of_device_id tsl2540_of_match[] = {
	{ .compatible = "ams,tsl2540" },
	{ .compatible = "amstaos,tsl2540" },	/* Amazon device trees */
	{ }
};
MODULE_DEVICE_TABLE(of, tsl2540_of_match);

static struct i2c_driver tsl2540_driver = {
	.driver = {
		.name = "tsl2540",
		.of_match_table = tsl2540_of_match,
		.pm = &tsl2540_pm_ops,
	},
	.probe = tsl2540_probe,
	.remove = tsl2540_remove,
	.id_table = tsl2540_id,
};
module_i2c_driver(tsl2540_driver);

MODULE_DESCRIPTION("ams TSL2540 ambient light sensor");
MODULE_LICENSE("GPL v2");
