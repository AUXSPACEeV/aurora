/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef APP_LIB_VBAT_H_
#define APP_LIB_VBAT_H_

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/zbus/zbus.h>

/**
 * @defgroup lib_vbat Battery voltage library
 * @ingroup lib
 * @{
 *
 * @brief Battery voltage samples on the z-bus.
 */

/** ZBUS channel for battery voltage samples. */
ZBUS_CHAN_DECLARE(vbat_data_chan);

/** @brief Battery voltage sample, the payload of @c vbat_data_chan. */
struct vbat_data {
	struct sensor_value voltage; /**< Battery voltage in V. */
};

/**
 * @brief Read the battery voltage, publish it on the z-bus and hand it back.
 *
 * @param dev Voltage sensor (the @c auxspace,vbat chosen node).
 * @param out Where to copy the sample, or NULL.
 * @return 0 on success, the sensor or z-bus error otherwise.
 */
int vbat_measure(const struct device *dev, struct vbat_data *out);

/** @} */

#endif /* APP_LIB_VBAT_H_ */
