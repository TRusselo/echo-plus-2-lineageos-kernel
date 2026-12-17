/*
 * ams TSL2540 lux and auto-gain arithmetic, kept free of kernel headers so
 * it can be unit-tested on a host.
 *
 * Integration time is (ATIME + 1) x 2.81 ms and full scale is 1024 counts
 * per step (65535 at most). Gains 1/2, 1, 4, 16, 64 and 128 are really
 * 0.5, 1, 4, 16, 67 and 140. Lux follows the ams application formula:
 * counts / (time_ms x gain) x 53 (device factor).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2.
 */
#ifndef TSL2540_CALC_H
#define TSL2540_CALC_H

#define TSL2540_NUM_GAINS	6
#define TSL2540_DEVICE_FACTOR	53
#define TSL2540_LOW_COUNTS	100	/* below this, step the gain up */

/* Real gain x 2, so 1/2x stays an integer. */
static const unsigned int tsl2540_gain_x2[TSL2540_NUM_GAINS] = {
	1, 2, 8, 32, 134, 280
};
static const unsigned char tsl2540_gain_cfg1[TSL2540_NUM_GAINS] = {
	0x00, 0x00, 0x01, 0x02, 0x03, 0x03
};
static const unsigned char tsl2540_gain_cfg2[TSL2540_NUM_GAINS] = {
	0x00, 0x04, 0x04, 0x04, 0x04, 0x14
};

static inline unsigned int tsl2540_full_scale(unsigned int atime)
{
	unsigned int fs = (atime + 1) * 1024;

	return fs > 65535 ? 65535 : fs;
}

/* Milli-lux from visible-channel counts. 2.81 ms = 281 / 100. */
static inline unsigned long long tsl2540_mlux(unsigned int counts,
					      unsigned int atime,
					      unsigned int gain)
{
	unsigned long long num = (unsigned long long)counts *
		TSL2540_DEVICE_FACTOR * 1000 * 100 * 2;
	unsigned long long den = (unsigned long long)(atime + 1) * 281 *
		tsl2540_gain_x2[gain];

	return num / den;
}

/* Gain index for the next reading. */
static inline unsigned int tsl2540_next_gain(unsigned int counts,
					     unsigned int atime,
					     unsigned int gain)
{
	if (counts >= tsl2540_full_scale(atime) / 10 * 9 && gain > 0)
		return gain - 1;
	if (counts < TSL2540_LOW_COUNTS && gain < TSL2540_NUM_GAINS - 1)
		return gain + 1;
	return gain;
}

#endif
