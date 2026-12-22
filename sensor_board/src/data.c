/**
 * @file data.c
 * @brief Flight-time logging lifecycle and telemetry glue for the sensor board.
 *
 * Drives the binary data logger across flight state transitions and enqueues
 * state-machine telemetry datapoints.
 *
 * Copyright (c) 2025-2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "data.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <zephyr/app_version.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#if defined(CONFIG_MCUMGR_GRP_OS_RESET_HOOK)
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#endif
#include <aurora/lib/baro.h>
#include <aurora/lib/data_logger.h>
#include <aurora/lib/notify.h>
#include <aurora/lib/state/config.h>
#include <aurora/lib/state/state.h>
#include <aurora/lib/vbat.h>

#if defined(CONFIG_AURORA_PAD_LINK)
#include <aurora/lib/pad_link.h>
#endif /* CONFIG_AURORA_PAD_LINK */

#if defined(CONFIG_DATA_LOGGER_BIN)
LOG_MODULE_DECLARE(main, CONFIG_SENSOR_BOARD_LOG_LEVEL);

K_THREAD_DEFINE(logger_thread, CONFIG_DATA_LOGGER_LOGGER_STACK_SIZE, logger_task, NULL, NULL, NULL,
		8, 0, 0);
#if defined(CONFIG_DATA_LOGGER_CONVERT)
K_THREAD_DEFINE(converter_thread, CONFIG_DATA_LOGGER_CONVERTER_STACK_SIZE, converter_task, NULL,
		NULL, NULL, 9, 0, 0);
#endif /* CONFIG_DATA_LOGGER_CONVERT */

/* Latched (until reboot) when opening the flight log at ARM time fails.
 * Feeds log_flight_log_online() so the state machine drops back from ARMED
 * to IDLE instead of sitting armed without a recording.  Deliberately never
 * cleared: clearing it on disarm would let the unchanged inputs re-arm
 * immediately and oscillate the pyro channels.
 */
static atomic_t flight_recording_failed = ATOMIC_INIT(0);

/* Flight metadata text, rebuilt at every arm.  Static: it is ~1 KiB and the
 * state machine task's stack has no room to spare.
 */
static char flight_meta[1024];

static __printf_like(2, 3) void meta_printf(size_t *off, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (*off >= sizeof(flight_meta)) {
		return;
	}

	va_start(ap, fmt);
	n = vsnprintf(flight_meta + *off, sizeof(flight_meta) - *off, fmt, ap);
	va_end(ap);

	if (n > 0) {
		*off = MIN(*off + (size_t)n, sizeof(flight_meta));
	}
}

/* Doubles go out at sensor_value (micro-unit) resolution, the same as the
 * records, so this does not depend on float printf support.
 */
static void meta_number(size_t *off, double x)
{
	/* Stays 0 if x is out of range */
	struct sensor_value sv = {0};

	sensor_value_from_double(&sv, x);
	meta_printf(off, "%s%d.%06d", (sv.val1 < 0 || sv.val2 < 0) ? "-" : "",
		    abs(sv.val1), abs(sv.val2));
}

#if defined(CONFIG_IMU)
static void meta_vec3(size_t *off, const char *key, const double v[3])
{
	meta_printf(off, "%s=", key);
	for (int i = 0; i < 3; i++) {
		if (i > 0) {
			meta_printf(off, ",");
		}
		meta_number(off, v[i]);
	}
	meta_printf(off, "\n");
}
#endif /* CONFIG_IMU */

/* What a log reader needs to interpret this flight: which firmware recorded
 * it, with which thresholds and filter tuning, and how the IMU was mounted
 * and calibrated.  One key=value per line.
 */
static const char *flight_meta_build(void)
{
	struct sm_thresholds th;
	const struct sm_config_field *fields;
	size_t count;
	size_t off = 0;

	flight_meta[0] = '\0';

	meta_printf(&off, "fw=%s\n", APP_VERSION_STRING);
#if defined(APP_BUILD_VERSION)
	meta_printf(&off, "build=%s\n", STRINGIFY(APP_BUILD_VERSION));
#endif
	meta_printf(&off, "board=%s\n", CONFIG_BOARD_TARGET);
	meta_printf(&off, "units=accel:m/s^2,gyro:rad/s,mag:gauss,"
		    "baro_pres:kPa,baro_temp:degC,orientation:deg,vbat:V\n");

	sm_backend_get_thresholds(&th);
	fields = sm_config_fields(&count);
	for (size_t i = 0; i < count; i++) {
		meta_printf(&off, "sm.%s=%d\n", fields[i].name,
			    sm_config_field_get(&th, &fields[i]));
	}

#if defined(CONFIG_FILTER_KALMAN)
	meta_printf(&off, "filter=kalman\n"
		    "filter.q_alt_milli=%d\n"
		    "filter.q_vel_milli=%d\n"
		    "filter.r_milli=%d\n"
		    "filter.apogee_debounce=%d\n",
		    CONFIG_FILTER_Q_ALT_MILLISCALE,
		    CONFIG_FILTER_Q_VEL_MILLISCALE,
		    CONFIG_FILTER_R_MILLISCALE,
		    CONFIG_FILTER_APOGEE_DEBOUNCE_SAMPLES);
#endif /* CONFIG_FILTER_KALMAN */

#if defined(CONFIG_IMU)
	const struct attitude *att = sensor_attitude();

	meta_printf(&off, "imu.up_axis=%c%c\n",
		    (CONFIG_IMU_UP_AXIS_SIGN > 0) ? '+' : '-',
		    "XYZ"[CONFIG_IMU_UP_AXIS_INDEX]);
	meta_printf(&off, "cal.calibrated=%d\n", attitude_is_calibrated(att));
	if (attitude_is_calibrated(att)) {
		meta_vec3(&off, "cal.gyro_bias", att->gyro_bias);
		meta_vec3(&off, "cal.accel_bias", att->accel_bias);
		meta_vec3(&off, "cal.g_b", att->g_b);
		meta_printf(&off, "cal.g_mag=");
		meta_number(&off, att->g_mag);
		meta_printf(&off, "\n");
	}
#endif /* CONFIG_IMU */

	if (off >= sizeof(flight_meta)) {
		LOG_WRN("flight metadata truncated to %zu B", sizeof(flight_meta));
	}

	return flight_meta;
}

#if defined(CONFIG_BARO)
/* The barometric ground reference keeps tracking ambient until the vehicle
 * leaves the pad, so it is recorded at BOOST, when baro.c has frozen it.
 * Every altitude in the flight is relative to this pressure.
 */
static void log_ground_reference(void)
{
	double ref_kpa;
	size_t off = 0;
	int rc;

	if (!atomic_get(&sm_logger_live) || baro_get_reference(&ref_kpa) != 0) {
		return;
	}

	flight_meta[0] = '\0';
	meta_printf(&off, "baro.ground_kpa=");
	meta_number(&off, ref_kpa);
	meta_printf(&off, "\n");

	rc = data_logger_write_meta(&sm_logger, flight_meta);
	if (rc != 0) {
		LOG_WRN("ground reference not logged (%d)", rc);
	}
}
#endif /* CONFIG_BARO */

static void log_begin_flight(void)
{
#if defined(CONFIG_DATA_LOGGER_CONVERT)
	/* Only meaningful when a converter can own the recorder after landing.
	 * Without one there is nothing to wait for.
	 */
	if (k_sem_take(&convert_idle, K_MSEC(LOG_ARM_CONVERT_TIMEOUT_MS)) != 0) {
		LOG_ERR("ARMED: prior conversion still running after %d ms — "
				"flight will not be logged",
			LOG_ARM_CONVERT_TIMEOUT_MS);
		atomic_set(&flight_recording_failed, 1);
#if defined(CONFIG_AURORA_NOTIFY)
		notify_error();
#endif
		return;
	}
	k_sem_give(&convert_idle);
#endif /* CONFIG_DATA_LOGGER_CONVERT */

	/* Deliberately no memset of sm_logger here since its state carries the
	 * mutex that serialises logger_task against data_logger_close().
	 */
	if (data_logger_init(&sm_logger, "flight", &data_logger_bin_formatter) != 0) {
		LOG_ERR("data_logger_init failed");
		atomic_set(&flight_recording_failed, 1);
#if defined(CONFIG_AURORA_NOTIFY)
		notify_error();
#endif
		return;
	}
	/* Losing the metadata is not worth refusing to record the flight. */
	int rc = data_logger_write_meta(&sm_logger, flight_meta_build());

	if (rc != 0) {
		LOG_WRN("flight metadata not recorded (%d)", rc);
	}

	data_logger_set_default(&sm_logger);
	if (data_logger_start(&sm_logger) != 0) {
		LOG_ERR("data_logger_start failed");
		atomic_set(&flight_recording_failed, 1);
		(void)data_logger_close(&sm_logger);
		data_logger_set_default(NULL);
#if defined(CONFIG_AURORA_NOTIFY)
		notify_error();
#endif
		return;
	}

	atomic_set(&sm_logger_live, 1);
}

static void log_end_flight(void)
{
	/* Callers run on the state machine task and the system workqueue
	 * (log_end_work, also scheduled by the reset hook): only one closes.
	 */
	if (!atomic_cas(&sm_logger_live, 1, 0)) {
		return;
	}

	(void)data_logger_stop(&sm_logger);
	(void)data_logger_close(&sm_logger);
	data_logger_set_default(NULL);
	data_logger_convert_request();
}

/* Delayable close: scheduled by the state-machine task on entry to
 * LANDED so the post-landed pad window gets logged before the logger is
 * closed and conversion kicks in.
 */
#if defined(CONFIG_MCUMGR_GRP_OS_RESET_HOOK)
/* Given after every run of log_end_work, for the reset hook to wait on. */
static K_SEM_DEFINE(log_end_done, 0, 1);
#endif

static void log_end_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	log_end_flight();
#if defined(CONFIG_MCUMGR_GRP_OS_RESET_HOOK)
	k_sem_give(&log_end_done);
#endif
}
static K_WORK_DELAYABLE_DEFINE(log_end_work, log_end_work_handler);
bool log_flight_log_online(void)
{
	/* An ARM-time open failure outranks the boot latch: the disk looked
	 * fine at boot but the recorder could not be opened when it mattered.
	 */
	if (atomic_get(&flight_recording_failed)) {
		return false;
	}
#if defined(CONFIG_DATA_LOGGER_DISK_AUTO_MKFS)
	return flight_log_online();
#else
	/* No disk bring-up module.  Nothing to gate on at boot. */
	return true;
#endif
}

bool log_flight_log_busy(void)
{
	return data_logger_convert_busy();
}

void log_handle_flight_lifecycle(const enum sm_state prev_state, const enum sm_state state)
{
	/* Flight-time logging lifecycle:
	 *  - IDLE→ARMED:  open the binary log (cancel any
	 *                 still-pending deferred close from a
	 *                 previous flight first). The FS backend
	 *                 keeps one file per boot session, so a
	 *                 re-arm appends rather than rotating.
	 *                 Calibration itself
	 *                 runs continuously while IDLE, potentially
	 *                 well before this arm edge, so it is
	 *                 deliberately not captured -- only the
	 *                 bounded flight-adjacent window from arming
	 *                 onward is.
	 *  - ARMED→BOOST: hand the formatter a BOOST event so
	 *                 the circular ring freezes forward,
	 *                 then record the now-frozen barometric
	 *                 ground reference.
	 *  - →LANDED:     hand a LANDED event and schedule the
	 *                 close POST_LANDED_PAD_MS later so the
	 *                 tail of the flight gets captured.
	 *  - →IDLE/ERROR: close immediately (no pad); cancel
	 *                 any pending deferred close.
	 */
	if (prev_state == SM_IDLE && state == SM_ARMED) {
		(void)k_work_cancel_delayable(&log_end_work);
		log_begin_flight();
	} else if (prev_state == SM_ARMED && state == SM_BOOST) {
		(void)data_logger_event(&sm_logger, DLE_BOOST);
#if defined(CONFIG_BARO)
		log_ground_reference();
#endif
	} else if (state == SM_LANDED) {
		(void)data_logger_event(&sm_logger, DLE_LANDED);
		(void)k_work_schedule(&log_end_work, K_MSEC(CONFIG_DATA_LOGGER_BIN_POST_LANDED_PAD_MS));
	} else if (state == SM_IDLE || state == SM_ERROR) {
		(void)k_work_cancel_delayable(&log_end_work);
		log_end_flight();
	}
}

/* log_resume_flight_after_reset - see data.h */
void log_resume_flight_after_reset(const enum sm_state state)
{
	/* The reset closed the previous log the hard way, so there is nothing
	 * open, nothing to cancel, and no deferred close pending.
	 */
	if (state != SM_ARMED) {
		return;
	}

	/* As when arming normally, a failure latches flight_recording_failed.
	 * log_flight_log_online() then takes the vehicle out of SM_ARMED.
	 */
	log_begin_flight();
}

void log_flight_telemetry(void)
{
	struct sm_inputs sm_in;
	sm_get_inputs(&sm_in);

	uint64_t ts = k_ticks_to_ns_floor64(k_uptime_ticks());
	struct datapoint kin_dp = {
		.timestamp_ns = ts,
		.type = AURORA_DATA_SM_KINEMATICS,
		.channel_count = 2,
	};
	sensor_value_from_double(&kin_dp.channels[0], sm_in.acceleration);
	sensor_value_from_double(&kin_dp.channels[1], sm_in.accel_vert);
	log_enqueue(&kin_dp);

	struct datapoint pose_dp = {
		.timestamp_ns = ts,
		.type = AURORA_DATA_SM_POSE,
		.channel_count = 2,
	};
	sensor_value_from_double(&pose_dp.channels[0], sm_in.velocity);
	sensor_value_from_double(&pose_dp.channels[1], sm_in.altitude);
	log_enqueue(&pose_dp);

	struct datapoint or_dp = {
		.timestamp_ns = ts,
		.type = AURORA_DATA_ORIENTATION,
		.channel_count = 3,
	};
	sensor_value_from_double(&or_dp.channels[0], sm_in.orientation[0]);
	sensor_value_from_double(&or_dp.channels[1], sm_in.orientation[1]);
	sensor_value_from_double(&or_dp.channels[2], sm_in.orientation[2]);
	log_enqueue(&or_dp);
}

#endif /* CONFIG_DATA_LOGGER_BIN */

#if defined(CONFIG_MCUMGR_GRP_OS_RESET_HOOK)
/*
 * "os reset" from SMP: close what is open on the card before the reboot.
 *
 * The flight lock only lets the reset through on the pad or after landing.
 * After landing the flight log stays open for the post-landed pad window
 * (log_end_work); closing it here keeps those last records.  The close runs
 * on the workqueue that normally does it and is only waited for: a card that
 * hangs costs at most CONFIG_SENSOR_BOARD_RESET_FLUSH_MS, then the board
 * resets anyway.  What is left of the budget goes to the text log, whose FS
 * backend syncs when the log thread runs out of messages; the reset itself
 * follows CONFIG_MCUMGR_GRP_OS_RESET_MS after the response.
 *
 * Never refuses the reset.
 */
static enum mgmt_cb_return reset_hook(uint32_t event, enum mgmt_cb_return prev_status,
				      int32_t *rc, uint16_t *group, bool *abort_more,
				      void *data, size_t data_size)
{
	int64_t deadline = k_uptime_get() + CONFIG_SENSOR_BOARD_RESET_FLUSH_MS;

	ARG_UNUSED(event);
	ARG_UNUSED(prev_status);
	ARG_UNUSED(rc);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);
	ARG_UNUSED(data);
	ARG_UNUSED(data_size);

#if defined(CONFIG_DATA_LOGGER_BIN)
	if (atomic_get(&sm_logger_live)) {
		k_sem_reset(&log_end_done);
		(void)k_work_reschedule(&log_end_work, K_NO_WAIT);
		if (k_sem_take(&log_end_done, K_MSEC(CONFIG_SENSOR_BOARD_RESET_FLUSH_MS)) != 0) {
			LOG_ERR("reset: flight log not closed after %d ms, resetting anyway",
				CONFIG_SENSOR_BOARD_RESET_FLUSH_MS);
		} else {
			LOG_INF("reset: flight log closed");
		}
	}
#endif /* CONFIG_DATA_LOGGER_BIN */

#if defined(CONFIG_LOG_MODE_DEFERRED) && defined(CONFIG_LOG_PROCESS_THREAD)
	while (log_buffered_cnt() > 0 && k_uptime_get() < deadline) {
		log_thread_trigger();
		k_msleep(10);
	}
#endif

	return MGMT_CB_OK;
}

static struct mgmt_callback reset_hook_cb = {
	.callback = reset_hook,
	.event_id = MGMT_EVT_OP_OS_MGMT_RESET,
};

static int reset_hook_init(void)
{
	mgmt_callback_register(&reset_hook_cb);
	return 0;
}
SYS_INIT(reset_hook_init, APPLICATION, 0);
#endif /* CONFIG_MCUMGR_GRP_OS_RESET_HOOK */

#if defined(CONFIG_VBAT) && DT_HAS_CHOSEN(auxspace_vbat)
/* Battery voltage changes slowly; cap the ADC sample rate independently of
 * the (much faster) state-machine telemetry cadence.
 */
#define VBAT_PERIOD_MS 500

static const struct device *const vbat_dev = DEVICE_DT_GET(DT_CHOSEN(auxspace_vbat));

void update_vbat(void)
{
	static int64_t next_sample_ms;
	struct vbat_data vbat;

	int64_t now = k_uptime_get();
	if (now < next_sample_ms) {
		return;
	}
	next_sample_ms = now + VBAT_PERIOD_MS;

	if (!device_is_ready(vbat_dev) || vbat_measure(vbat_dev, &vbat) != 0) {
		return;
	}

#if defined(CONFIG_DATA_LOGGER_BIN)
	struct datapoint dp = {
		.timestamp_ns = k_ticks_to_ns_floor64(k_uptime_ticks()),
		.type = AURORA_DATA_VBAT,
		.channel_count = 1,
		.channels = {vbat.voltage},
	};
	log_enqueue(&dp);
#endif /* CONFIG_DATA_LOGGER_BIN */
}
#endif /* CONFIG_VBAT && DT_HAS_CHOSEN(auxspace_vbat) */

#if defined(CONFIG_AURORA_PAD_LINK)

void update_pad_link_data(void)
{
	struct sm_inputs sm_snap;

	sm_get_inputs(&sm_snap);
	pad_link_publish_sm(sm_get_state(), sm_get_type(), &sm_snap);
}
#endif /* CONFIG_AURORA_PAD_LINK */
