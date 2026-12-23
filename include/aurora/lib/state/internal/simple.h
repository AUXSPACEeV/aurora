/*
 * Copyright (c) 2025-2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Backend types for the simple state machine.
 *
 * This is an INTERNAL header: it defines the implementation-specific types
 * that the public API in <aurora/lib/state/state.h> is built on.  The state
 * core routes it in for you.  Applications must include
 * <aurora/lib/state/state.h> and never this file directly, so that no code
 * binds itself to a particular backend.  Direct inclusion is rejected below.
 */
#ifndef AURORA_STATE_BACKEND_INTERNAL
#error "Do not include <aurora/lib/state/internal/simple.h> directly; " \
       "include <aurora/lib/state/state.h> instead."
#endif /* AURORA_STATE_BACKEND_INTERNAL */

#ifndef APP_LIB_STATE_SIMPLE_H_
#define APP_LIB_STATE_SIMPLE_H_

/*-----------------------------------------------------------
 * States
 *----------------------------------------------------------*/

/**
 * @brief State identifiers for the rocket state machine.
 *
 * These represent the discrete system states from power-on through
 * flight, recovery, and landing detection.
 */
enum sm_state {
	SM_IDLE = 0,	/**< System idle and unarmed, awaiting arm conditions. */
	SM_ARMED,		/**< Calibrated, recovery live, monitoring for liftoff start. */
	SM_BOOST,		/**< Acceleration confirmed. */
	SM_BURNOUT,		/**< Motor burnout. */
	SM_APOGEE,		/**< Apogee detected. */
	SM_MAIN,		/**< Main descent phase. */
	SM_REDUNDANT,	/**< Recovery devices are or should be deployed. */
	SM_LANDED,		/**< Rocket is confirmed landed. */
	SM_ERROR,		/**< State machine error occurred. */
};

/**
* @addtogroup lib_state
* @{
*/

/*-----------------------------------------------------------
 * Threshold definitions
 *----------------------------------------------------------*/

/**
 * @brief Threshold configuration for the rocket state machine.
 *
 * Defines thresholds for state transitions based on orientation,
 * altitude, acceleration, and timing.
 */
 struct sm_thresholds {
	/* Sensor Metrics */
	int T_AB;	/**< Acceleration threshold for ARMED -> BOOST transition. */
	int T_H;	/**< Altitude threshold for ARMED -> BOOST transition. */
	int T_BB;	/**< Acceleration threshold for BOOST -> BURNOUT transition. */
	int T_M;	/**< Descent height threshold for APOGEE -> MAIN transition. */
	int T_L;	/**< Velocity threshold for landing detection. */
	int T_OA;	/**< Orientation threshold for IDLE -> ARMED transition. */
	int T_OI;	/**< Orientation threshold for ARMED -> IDLE transition. */
	int N_OI;	/**< Consecutive below-T_OI samples required to disarm (>=1). */

	/* Timers */
	int DT_AB;	/**< Time for T_AB and T_H assertion (ms). */
	int DT_L;	/**< Time for T_L assertion (ms). */

	/* Timeouts */
	int TO_A;	/**< Max time allowed in APOGEE state before abort (ms). */
	int TO_M;	/**< Time between MAIN and REDUNDANT (ms). */
	int TO_R;	/**< Max time allowed in REDUNDANT state before abort (ms). */
};

/*-----------------------------------------------------------
 * Inputs (sensor readings)
 *----------------------------------------------------------*/


/**
 * @brief Sensor input structure for the state machine.
 *
 * These values must be filled each update cycle to evaluate
 * state transitions.
 */
struct sm_inputs {
	int armed;			/**< System armed status (non-zero = armed). */
	int log_ready;			/**< Flight-log readiness (non-zero = logging available). Required, together with @ref armed and @ref calibrated, to leave IDLE for ARMED. */
	int log_busy;			/**< Non-zero while the flight log is temporarily occupied (post-flight conversion). Arming waits for it to clear instead of failing, so unlike a low @ref log_ready this is not an error. */
	int calibrated;			/**< Non-zero once attitude calibration has finished for this arm cycle. Required, together with @ref armed and @ref log_ready, to leave IDLE for ARMED. */
	double orientation[3];		/**< Current orientation reading (yaw, pitch, roll). */
	double acceleration;		/**< Current acceleration reading (magnitude, m/s^2). */
	double accel_vert;		/**< World-frame vertical acceleration (m/s^2, gravity-removed, positive up). */
	double velocity;		/**< Current vertical velocity. */
	double altitude;		/**< Current altitude measurement. */
};

/**
 * @brief Return a human-readable name for the given state.
 *
 * @param state State value.
 * @return Pointer to a static string, or "UNKNOWN" if invalid.
 */
const char *sm_state_str(enum sm_state state);

/** @} */

#endif /* APP_LIB_STATE_SIMPLE_H_ */
