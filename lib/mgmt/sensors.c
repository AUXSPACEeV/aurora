/**
 * @file sensors.c
 * @brief aurora group "sensors" command: the latest sample of every source.
 *
 * zbus listeners copy each published sample into a snapshot under a
 * spinlock, in the publisher's thread.  The SMP handler only takes that
 * spinlock, never a channel lock, so a request can't make a publish fail.
 *
 * Every number is an integer in thousandths of the source's unit (see
 * doc/lib/mgmt.md); each source carries its own age.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <math.h>

#include <zcbor_encode.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>
#include <zephyr/spinlock.h>

#include <aurora/lib/state/state.h>

#if defined(CONFIG_IMU)
#include <aurora/lib/imu.h>
#endif
#if defined(CONFIG_BARO)
#include <aurora/lib/baro.h>
#endif
#if defined(CONFIG_VBAT)
#include <aurora/lib/vbat.h>
#endif

#include "aurora_mgmt_internal.h"

/** Latest sample per source; *_ms is its uptime, -1 = none yet. */
static struct snapshot {
#if defined(CONFIG_IMU)
	struct imu_data imu;
	int64_t imu_ms;
#endif
#if defined(CONFIG_BARO)
	struct baro_data baro;
	int64_t baro_ms;
#endif
#if defined(CONFIG_VBAT)
	struct vbat_data vbat;
	int64_t vbat_ms;
#endif
	char unused; /* keeps the struct non-empty without any source */
} snap = {
#if defined(CONFIG_IMU)
	.imu_ms = -1,
#endif
#if defined(CONFIG_BARO)
	.baro_ms = -1,
#endif
#if defined(CONFIG_VBAT)
	.vbat_ms = -1,
#endif
};
static struct k_spinlock snap_lock;

/*-----------------------------------------------------------
 * Listeners (run in the publisher's thread)
 *----------------------------------------------------------*/

#if defined(CONFIG_IMU)
static void on_imu(const struct zbus_channel *chan)
{
	K_SPINLOCK(&snap_lock) {
		snap.imu = *(const struct imu_data *)zbus_chan_const_msg(chan);
		snap.imu_ms = k_uptime_get();
	}
}
ZBUS_LISTENER_DEFINE(mgmt_imu_lis, on_imu);
ZBUS_CHAN_ADD_OBS(imu_data_chan, mgmt_imu_lis, 5);
#endif /* CONFIG_IMU */

#if defined(CONFIG_BARO)
static void on_baro(const struct zbus_channel *chan)
{
	K_SPINLOCK(&snap_lock) {
		snap.baro = *(const struct baro_data *)zbus_chan_const_msg(chan);
		snap.baro_ms = k_uptime_get();
	}
}
ZBUS_LISTENER_DEFINE(mgmt_baro_lis, on_baro);
ZBUS_CHAN_ADD_OBS(baro_data_chan, mgmt_baro_lis, 5);
#endif /* CONFIG_BARO */

#if defined(CONFIG_VBAT)
static void on_vbat(const struct zbus_channel *chan)
{
	K_SPINLOCK(&snap_lock) {
		snap.vbat = *(const struct vbat_data *)zbus_chan_const_msg(chan);
		snap.vbat_ms = k_uptime_get();
	}
}
ZBUS_LISTENER_DEFINE(mgmt_vbat_lis, on_vbat);
ZBUS_CHAN_ADD_OBS(vbat_data_chan, mgmt_vbat_lis, 5);
#endif /* CONFIG_VBAT */

/*-----------------------------------------------------------
 * Encoding
 *----------------------------------------------------------*/

static bool put_age(zcbor_state_t *zse, int64_t now, int64_t ms)
{
	return zcbor_tstr_put_lit(zse, "age_ms") && zcbor_int64_put(zse, now - ms);
}

static __maybe_unused bool put_sv(zcbor_state_t *zse, const struct sensor_value *v)
{
	return zcbor_int64_put(zse, sensor_value_to_milli(v));
}

static __maybe_unused bool put_sv_list(zcbor_state_t *zse,
				       const struct sensor_value *v, size_t n)
{
	bool ok = zcbor_list_start_encode(zse, n);

	for (size_t i = 0; ok && i < n; i++) {
		ok = put_sv(zse, &v[i]);
	}

	return ok && zcbor_list_end_encode(zse, n);
}

/** Thousandths of @p x; null if it isn't a finite, representable number. */
static bool put_double(zcbor_state_t *zse, double x)
{
	if (!isfinite(x) || fabs(x) > 1e15) {
		return zcbor_nil_put(zse, NULL);
	}

	return zcbor_int64_put(zse, llround(x * 1000.0));
}

static bool put_flight(zcbor_state_t *zse, int64_t now, int64_t ms,
		       const struct sm_inputs *in)
{
	bool ok = zcbor_tstr_put_lit(zse, "flight") &&
		  zcbor_map_start_encode(zse, 7) &&
		  put_age(zse, now, ms) &&
		  zcbor_tstr_put_lit(zse, "altitude") &&
		  put_double(zse, in->altitude) &&
		  zcbor_tstr_put_lit(zse, "velocity") &&
		  put_double(zse, in->velocity) &&
		  zcbor_tstr_put_lit(zse, "acceleration") &&
		  put_double(zse, in->acceleration) &&
		  zcbor_tstr_put_lit(zse, "accel_vert") &&
		  put_double(zse, in->accel_vert) &&
		  zcbor_tstr_put_lit(zse, "orientation") &&
		  zcbor_list_start_encode(zse, 3);

	for (size_t i = 0; ok && i < 3; i++) {
		ok = put_double(zse, in->orientation[i]);
	}

	return ok && zcbor_list_end_encode(zse, 3) &&
	       zcbor_tstr_put_lit(zse, "calibrated") &&
	       zcbor_bool_put(zse, in->calibrated != 0) &&
	       zcbor_map_end_encode(zse, 7);
}

/*-----------------------------------------------------------
 * Handler
 *----------------------------------------------------------*/

/* aurora_mgmt_sensors_read - see aurora_mgmt_internal.h */
int aurora_mgmt_sensors_read(struct smp_streamer *ctxt)
{
	zcbor_state_t *zse = ctxt->writer->zs;
	struct sm_inputs in;
	struct snapshot s;
	int64_t in_ms = sm_get_inputs(&in);
	int64_t now;
	bool ok;

	K_SPINLOCK(&snap_lock) {
		s = snap;
	}
	now = k_uptime_get();

	ok = zcbor_tstr_put_lit(zse, "uptime_ms") && zcbor_int64_put(zse, now);

#if defined(CONFIG_IMU)
	if (ok && s.imu_ms >= 0) {
		ok = zcbor_tstr_put_lit(zse, "imu") &&
		     zcbor_map_start_encode(zse, 3) &&
		     put_age(zse, now, s.imu_ms) &&
		     zcbor_tstr_put_lit(zse, "accel") &&
		     put_sv_list(zse, s.imu.accel, IMU_NUM_AXES) &&
		     zcbor_tstr_put_lit(zse, "gyro") &&
		     put_sv_list(zse, s.imu.gyro, IMU_NUM_AXES) &&
		     zcbor_map_end_encode(zse, 3);
	}
#endif /* CONFIG_IMU */

#if defined(CONFIG_BARO)
	if (ok && s.baro_ms >= 0) {
		ok = zcbor_tstr_put_lit(zse, "baro") &&
		     zcbor_map_start_encode(zse, 3) &&
		     put_age(zse, now, s.baro_ms) &&
		     zcbor_tstr_put_lit(zse, "pressure") &&
		     put_sv(zse, &s.baro.pressure) &&
		     zcbor_tstr_put_lit(zse, "temperature") &&
		     put_sv(zse, &s.baro.temperature) &&
		     zcbor_map_end_encode(zse, 3);
	}
#endif /* CONFIG_BARO */

	if (ok && in_ms >= 0) {
		ok = put_flight(zse, now, in_ms, &in);
	}

#if defined(CONFIG_VBAT)
	if (ok && s.vbat_ms >= 0) {
		ok = zcbor_tstr_put_lit(zse, "vbat") &&
		     zcbor_map_start_encode(zse, 2) &&
		     put_age(zse, now, s.vbat_ms) &&
		     zcbor_tstr_put_lit(zse, "voltage") &&
		     put_sv(zse, &s.vbat.voltage) &&
		     zcbor_map_end_encode(zse, 2);
	}
#endif /* CONFIG_VBAT */

	return ok ? MGMT_ERR_EOK : MGMT_ERR_EMSGSIZE;
}
