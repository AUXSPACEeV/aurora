/**
 * @file vbat.c
 * @brief Battery voltage samples on the z-bus.
 *
 * The application decides when to sample; this file only reads the
 * voltage sensor and publishes the result, so readers outside the flight
 * thread never touch the ADC.
 *
 * Copyright (c) 2026, Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
#include <zephyr/zbus/zbus.h>

#include <aurora/lib/vbat.h>

LOG_MODULE_REGISTER(vbat, CONFIG_AURORA_SENSORS_LOG_LEVEL);

ZBUS_CHAN_DEFINE(vbat_data_chan,
		 struct vbat_data,
		 NULL,
		 NULL,
		 ZBUS_OBSERVERS_EMPTY,
		 ZBUS_MSG_INIT(0));

/* vbat_measure - see vbat.h */
int vbat_measure(const struct device *dev, struct vbat_data *out)
{
	struct vbat_data sample;
	int ret;

	ret = sensor_sample_fetch(dev);
	if (ret == 0) {
		ret = sensor_channel_get(dev, SENSOR_CHAN_VOLTAGE, &sample.voltage);
	}
	if (ret != 0) {
		LOG_WRN_RATELIMIT("vbat read failed (%d)", ret);
		return ret;
	}

	if (out != NULL) {
		*out = sample;
	}

	ret = zbus_chan_pub(&vbat_data_chan, &sample, K_NO_WAIT);
	if (ret != 0) {
		LOG_ERR_RATELIMIT("Failed to publish vbat data (%d)", ret);
	}

	return ret;
}
