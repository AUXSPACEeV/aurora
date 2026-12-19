/**
 * @file state.c
 * @brief Common core for the AURORA flight state machine.
 *
 * Implements the public API declared in state.h that is independent of any
 * particular state machine implementation: lifecycle (init/deinit), the
 * update entry point and its input filtering, the current-state accessor,
 * and the error-handling machinery.  The backend-specific transition logic
 * lives in a separate backend translation unit (e.g. simple.c) selected at
 * build time; this core drives it through the sm_backend_* hooks and the
 * backend drives this core back through sm_transition() / sm_event() /
 * sm_do_error_handling().
 *
 * Copyright (c) 2025-2026, Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

 #include <string.h>
 #include <zephyr/kernel.h>
 #include <zephyr/logging/log.h>
 #include <zephyr/spinlock.h>

#include <aurora/lib/state/state.h>
#include "state_internal.h"

#include <aurora/lib/state/audit.h>

#if defined(CONFIG_DATA_LOGGER)
#include <aurora/lib/data_logger.h>
#endif /* CONFIG_DATA_LOGGER */

#if defined(CONFIG_AURORA_STATE_MACHINE_RETAIN)
#include <aurora/lib/state/retain.h>
#endif /* CONFIG_AURORA_STATE_MACHINE_RETAIN */

#if defined(CONFIG_FILTER)
#include <aurora/lib/filter.h>
static struct filter filter;
#endif /* CONFIG_FILTER */

LOG_MODULE_REGISTER(state_machine, CONFIG_STATE_MACHINE_LOG_LEVEL);

/*-----------------------------------------------------------
 * Prototypes
 *----------------------------------------------------------*/

/**
 * @brief Default error handler when no user callback is registered.
 *
 * @param reason Why the state machine entered SM_ERROR.
 * @param args Unused opaque argument (always NULL).
 * @return Always returns -EIO.
 */
static int fallback_sm_error_handler(enum sm_error_reason reason, void *args);

/*-----------------------------------------------------------
 * Internal State
 *----------------------------------------------------------*/
static enum sm_state current_state = SM_IDLE; /**< Active flight state. */
static struct sm_inputs last_inputs; /**< Last inputs evaluated by the backend. */
static int64_t last_inputs_ms = -1; /**< Uptime of last_inputs, -1 = none yet. */
/** Guards last_inputs and last_inputs_ms: readers run in other threads. */
static struct k_spinlock inputs_lock;

static struct k_spinlock err_lock; /**< Spinlock protecting error callback invocation. */
static struct sm_error_handling_args err_hdl = {
	.cb = &fallback_sm_error_handler,
	.args = NULL,
};

/* Why the machine is (or last was) in SM_ERROR.  Recorded by
 * sm_do_error_handling() so re-invocations from the SM_ERROR state keep
 * reporting the original cause to the callback.
 */
static enum sm_error_reason err_reason = SM_ERR_UNKNOWN;

/*-----------------------------------------------------------
 * Transition / audit helpers (see state_internal.h)
 *----------------------------------------------------------*/

/* sm_transition – see state_internal.h */
void sm_transition(enum sm_state new_state)
{
#if defined(CONFIG_AURORA_STATE_MACHINE_AUDIT)
	sm_audit_transition(current_state, new_state);
#endif /* CONFIG_AURORA_STATE_MACHINE_AUDIT */
	current_state = new_state;

#if defined(CONFIG_AURORA_STATE_MACHINE_RETAIN)
	sm_retain_save(current_state);
#endif /* CONFIG_AURORA_STATE_MACHINE_RETAIN */
}

/* sm_event – see state_internal.h */
void sm_event(enum sm_event_id event)
{
#if defined(CONFIG_AURORA_STATE_MACHINE_AUDIT)
	sm_audit_event(current_state, event);
#else
	ARG_UNUSED(event);
#endif /* CONFIG_AURORA_STATE_MACHINE_AUDIT */
}

#define SM_EVENT_TEXT(id, text) [id] = text,
static const char *const sm_event_text[SM_EV_COUNT] = {
	SM_EVENT_LIST(SM_EVENT_TEXT)
};

/* sm_event_str – see audit.h */
const char *sm_event_str(enum sm_event_id event)
{
	if ((unsigned int)event >= SM_EV_COUNT) {
		return "unknown event";
	}

	return sm_event_text[event];
}

#if defined(CONFIG_DATA_LOGGER)
/* The data logger stores states and events as numbers; these give its
 * text formatters the names.  See data_logger.h.
 */
const char *data_logger_sm_state_name(uint8_t state)
{
	return sm_state_str((enum sm_state)state);
}

const char *data_logger_sm_event_name(uint16_t event)
{
	return event < SM_EV_COUNT ? sm_event_text[event] : NULL;
}
#endif /* CONFIG_DATA_LOGGER */

/*-----------------------------------------------------------
 * Error handling
 *----------------------------------------------------------*/

static int fallback_sm_error_handler(enum sm_error_reason reason, void *args)
{
	ARG_UNUSED(args);
	LOG_ERR("State Machine encountered an unrecoverable error (%s)",
		sm_error_reason_str(reason));

	return -EIO;
}

/* sm_do_error_handling – see state_internal.h */
void sm_do_error_handling(enum sm_error_reason reason)
{
	int ret;
	k_spinlock_key_t key = k_spin_lock(&err_lock);

	if (current_state != SM_ERROR) {
		err_reason = reason;
		sm_transition(SM_ERROR);
	}

	if (err_hdl.cb == NULL) {
		LOG_ERR("No fallback handler defined for state machine errors!");
		goto out;
	}

	ret = err_hdl.cb(err_reason, err_hdl.args);
	if (ret == 0) {
		sm_event(SM_EV_ERROR_MITIGATED);
		sm_backend_stop_timers();
		err_reason = SM_ERR_UNKNOWN;
		sm_transition(SM_IDLE);
	} else {
		LOG_ERR("State Machine error handler failed with code %d", ret);
	}

out:
	k_spin_unlock(&err_lock, key);
}

/* sm_error_retry – see state_internal.h */
void sm_error_retry(void)
{
	/* Try to fix the error; re-report the original cause. */
	sm_do_error_handling(err_reason);
}

#if defined(CONFIG_FILTER)
/* sm_filter_detect_apogee – see state_internal.h */
int sm_filter_detect_apogee(void)
{
	return filter_detect_apogee(&filter);
}
#endif /* CONFIG_FILTER */

/*-----------------------------------------------------------
 * Initialization / Deinitialization
 *----------------------------------------------------------*/

/* sm_init – see state.h */
void sm_init(const struct sm_thresholds *cfg,
	     struct sm_error_handling_args *sm_err_hdl)
{
#if defined(CONFIG_FILTER)
	int ret = filter_init(&filter);
	if (ret) {
		LOG_ERR("Could not initialize filter (%d).", ret);
		return;
	}
#endif /* CONFIG_FILTER */

#if defined(CONFIG_AURORA_STATE_MACHINE_RBF)
	if (sm_rbf_init() < 0) {
		/* The interlock reports safe on failure, so the machine is
		 * held in IDLE rather than arming on a pin it cannot read.
		 */
		LOG_ERR("RBF arm input unavailable, machine will not arm");
	}
#endif /* CONFIG_AURORA_STATE_MACHINE_RBF */

	sm_backend_init(cfg);
	current_state = SM_IDLE;
	err_reason = SM_ERR_UNKNOWN;
	sm_event(SM_EV_INITIALIZED);

	/* Boot status of the firmware image, for the arm gate.  Before the
	 * recovery below, which is an arming as well.
	 */
	sm_image_init();

	if (sm_err_hdl != NULL) {
		err_hdl.cb = sm_err_hdl->cb;
		err_hdl.args = sm_err_hdl->args;
	}

#if defined(CONFIG_AURORA_STATE_MACHINE_RETAIN)
	{
		enum sm_state resumed;

		if (sm_retain_restore(&resumed) == 0) {
			/* Restoring ARMED skips the IDLE to ARMED step, so
			 * it gets the image check of that step here.  The
			 * vehicle could not have armed on a bad image, so
			 * this only catches a status changed behind the
			 * flight lock's back.
			 */
			if (!sm_image_arm_permitted()) {
				LOG_WRN("watchdog reset during %s, but the "
					"firmware image is not confirmed; "
					"staying in IDLE",
					sm_state_str(resumed));
				sm_event(SM_EV_WDT_REFUSED_IMAGE);
				sm_retain_invalidate();
				return;
			}

#if defined(CONFIG_AURORA_STATE_MACHINE_RBF)
			if (sm_rbf_resync() != 0 || !sm_rbf_armed()) {
				LOG_WRN("watchdog reset during %s, but the RBF "
					"interlock reports safe; staying in IDLE",
					sm_state_str(resumed));
				sm_event(SM_EV_WDT_REFUSED_SAFE);
				sm_retain_invalidate();
				return;
			}
#endif /* CONFIG_AURORA_STATE_MACHINE_RBF */

			LOG_WRN("watchdog reset on the pad: resuming in %s "
				"(recovery %u)",
				sm_state_str(resumed),
				(unsigned int)sm_retain_recovery_count());

			sm_transition(resumed);
			sm_event(SM_EV_WDT_RECOVERED);
		}
	}
#endif /* CONFIG_AURORA_STATE_MACHINE_RETAIN */
}

/* sm_set_thresholds – see state.h */
int sm_set_thresholds(const struct sm_thresholds *cfg)
{
	if (current_state != SM_IDLE) {
		return -EBUSY;
	}

	sm_backend_set_thresholds(cfg);
	sm_event(SM_EV_THRESHOLDS_CHANGED);

	return 0;
}

/* sm_deinit – see state.h */
void sm_deinit(void)
{
	sm_backend_deinit();
	K_SPINLOCK(&inputs_lock) {
		memset(&last_inputs, 0, sizeof(last_inputs));
		last_inputs_ms = -1;
	}
	sm_event(SM_EV_RESET);
	current_state = SM_IDLE;
	err_reason = SM_ERR_UNKNOWN;

#if defined(CONFIG_AURORA_STATE_MACHINE_RETAIN)
	sm_retain_invalidate();
#endif /* CONFIG_AURORA_STATE_MACHINE_RETAIN */
}

int sm_get_armed() {
#if defined(CONFIG_AURORA_STATE_MACHINE_RBF)
	if (sm_inflight()) {
		/* When the rocket is in the air, disarming isn't possible
		 * anymore.
		 */
		return 1;
	}
	/* The mechanical interlock is the authority on arming: whatever
	 * the caller put in .armed is overridden by the pin.
	 */
	return sm_rbf_armed() ? 1 : 0;
#else
	/* No arm input to override .armed with, by design:
	 *   ARM_TILT  - the orientation gate in the backend is the interlock.
	 *   ARM_POWER - the upstream power rail is the interlock, so running
	 *               at all means armed (see AURORA_STATE_MACHINE_ARM_POWER).
	 */
	return 1;
#endif /* CONFIG_AURORA_STATE_MACHINE_RBF */
}

/*-----------------------------------------------------------
 * Update
 *----------------------------------------------------------*/

/* sm_update – see state.h */
void sm_update(const struct sm_inputs *inputs)
{
	__ASSERT(inputs != NULL, "sm_inputs are NULL.");

	static double previous_altitude = 0.0;
	struct sm_inputs in = *inputs;

#if defined(CONFIG_FILTER)
	static uint64_t last_time_ns = 0;

	uint64_t current_time_ns = k_ticks_to_ns_floor64(k_uptime_ticks());

	if (last_time_ns != 0) {
		filter_predict(&filter, current_time_ns - last_time_ns,
			       in.accel_vert);
		filter_update(&filter, in.altitude);
	}
	last_time_ns = current_time_ns;

	in.altitude = filter.state[0];
	in.velocity = filter.state[1];
#endif /* CONFIG_FILTER */

	sm_backend_step(&in, previous_altitude);
	previous_altitude = in.altitude;

	K_SPINLOCK(&inputs_lock) {
		last_inputs = in;
		last_inputs_ms = k_uptime_get();
	}
}

/* sm_update_force – see state.h */
void sm_update_force(enum sm_state transition_to)
{
	sm_transition(transition_to);
}

/*-----------------------------------------------------------
 * Getters
 *----------------------------------------------------------*/

/* sm_get_state – see state.h */
enum sm_state sm_get_state(void)
{
	return current_state;
}

/* sm_get_inputs – see state.h */
int64_t sm_get_inputs(struct sm_inputs *out)
{
	int64_t ms = -1;

	K_SPINLOCK(&inputs_lock) {
		*out = last_inputs;
		ms = last_inputs_ms;
	}

	return ms;
}

/* sm_error_reason_str – see state.h */
const char *sm_error_reason_str(enum sm_error_reason reason)
{
	switch (reason) {
	case SM_ERR_UNKNOWN:		return "UNKNOWN";
	case SM_ERR_LOG_OFFLINE:	return "LOG_OFFLINE";
	case SM_ERR_APOGEE_TIMEOUT:	return "APOGEE_TIMEOUT";
	case SM_ERR_REDUNDANT_TIMEOUT:	return "REDUNDANT_TIMEOUT";
	default:			return "UNKNOWN";
	}
}
