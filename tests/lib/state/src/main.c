/**
 * @file main.c
 * @brief Unit tests for the simple state machine.
 *
 * Copyright (c) 2025-2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/ztest.h>
#include <aurora/lib/state/state.h>

/* Build an orientation vector (yaw, pitch, roll) whose up-axis elevation
 * equals @p elev degrees.  Setting roll=0 and pitch=90-elev gives
 * elevation = asin(cos(pitch)*cos(roll)) = elev (matches the helper used
 * by the state machine).
 */
#define ORIENT(elev) { 0.0, 90.0 - (double)(elev), 0.0 }

static inline void set_elevation(double orientation[3], double elev_deg)
{
	orientation[0] = 0.0;
	orientation[1] = 90.0 - elev_deg;
	orientation[2] = 0.0;
}

/** @brief Test threshold configuration with fast timers for unit testing. */
static const struct sm_thresholds simple_state_cfg = {
	/* Sensor Metrics */
	.T_AB = 30,	// 30 m/s^2
	.T_H = 50,	// 50 m
	.T_BB = 15,	// 15 m/s^2
	.T_M = 200,	// 200 m
	.T_L = 2,	// 2 m/s
	.T_OA = 85,	// 85 degrees
	.T_OI = 70,	// 70 degrees
	.N_OI = 1,	// 1 sample

	/* Timers */
	.DT_AB = 100,	// 100 ms
	.DT_L = 150,	// 150 ms

	/* Timeouts */
	.TO_A = 200,	// 200 ms
	.TO_M = 150,	// 150 ms
	.TO_R = 250,	// 250 ms
};

/** @brief Test fixture setup — initialize state machine before each test. */
static void simple_state_machine_mock_before(void *fixture)
{
	sm_init(&simple_state_cfg, NULL);  // TODO: error handling tests
}

/** @brief Test fixture teardown — deinitialize state machine after each test. */
static void simple_state_machine_mock_after(void *fixture)
{
	sm_deinit();
}

/** @brief Track error handler invocations for testing. */
static int error_handler_call_count;
static int mock_error_handler_rc;
static enum sm_error_reason last_error_reason;
static int mock_error_handler(enum sm_error_reason reason, void *args)
{
	error_handler_call_count++;
	last_error_reason = reason;
	return mock_error_handler_rc;
}

/** @brief Helper to transition the state machine from IDLE to ARMED. */
static inline void put_state_armed(struct sm_inputs *in)
{
	in->armed = 0;
	sm_update(in);
	zassert_equal(sm_get_state(), SM_IDLE, "State should be disarmed to IDLE");

	in->armed = 1;
	in->log_ready = 1;
	in->calibrated = 1;
	set_elevation(in->orientation, simple_state_cfg.T_OA);
	sm_update(in);
	zassert_equal(sm_get_state(), SM_ARMED, "State should be ARMED");
}

/** @brief Helper to transition from ARMED to BOOST. */
static inline void put_state_boost(struct sm_inputs *in)
{
	put_state_armed(in);

	in->acceleration = simple_state_cfg.T_AB;
	in->altitude = simple_state_cfg.T_H;
	sm_update(in);

	k_sleep(K_MSEC(simple_state_cfg.DT_AB));
	sm_update(in);
	zassert_equal(sm_get_state(), SM_BOOST, "State should be BOOST");
}

/** @brief Helper to transition from BOOST to BURNOUT. */
static inline void put_state_burnout(struct sm_inputs *in)
{
	put_state_boost(in);

	in->acceleration = simple_state_cfg.T_BB - 1.0;
	sm_update(in);
	zassert_equal(sm_get_state(), SM_BURNOUT, "State should be BURNOUT");
}

/** @brief Helper to transition from BURNOUT to APOGEE. */
static inline void put_state_apogee(struct sm_inputs *in)
{
	put_state_burnout(in);

	/* First update sets previous_altitude high */
	in->altitude = 1000.0;
	in->velocity = 10.0;
	sm_update(in);
	zassert_equal(sm_get_state(), SM_BURNOUT, "State should still be BURNOUT");

	/* Second update: velocity <= 0 and altitude < previous */
	in->altitude = 999.0;
	in->velocity = 0.0;
	sm_update(in);
	zassert_equal(sm_get_state(), SM_APOGEE, "State should be APOGEE");
}

/** @brief Helper to transition from APOGEE to MAIN. */
static inline void put_state_main(struct sm_inputs *in)
{
	put_state_apogee(in);

	in->altitude = simple_state_cfg.T_M - 1.0;
	sm_update(in);
	zassert_equal(sm_get_state(), SM_MAIN, "State should be MAIN");
}

/** @brief Helper to transition from MAIN to REDUNDANT. */
static inline void put_state_redundant(struct sm_inputs *in)
{
	put_state_main(in);

	k_sleep(K_MSEC(simple_state_cfg.TO_M));
	sm_update(in);
	zassert_equal(sm_get_state(), SM_REDUNDANT, "State should be REDUNDANT");
}

ZTEST_SUITE(simple_state_tests, NULL, NULL, simple_state_machine_mock_before, simple_state_machine_mock_after, NULL);

/**
 * @brief Test Simple State Setup
 *
 * This test verifies the simple state setup mechanism
 *
 */
ZTEST(simple_state_tests, test_states_setup)
{
	zassert_equal(sm_get_state(), SM_IDLE, "Initial state should be DISARMED");
	sm_deinit();
	zassert_equal(sm_get_state(), SM_IDLE, "Initial state should be DISARMED");
}

/**
 * @brief Test Simple State Updates in IDLE
 *
 * This test verifies the simple state update mechanism in IDLE
 *
 */
ZTEST(simple_state_tests, test_state_idle)
{
	struct sm_inputs inputs = {
		.armed = 0,
		.orientation = ORIENT(0),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* test setup case */
	zassert_equal(sm_get_state(), SM_IDLE, "Initial state should be IDLE");

	/* test first update is still idle */
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should still be IDLE");

	/* test update ARM without orientation */
	inputs.armed = 1;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should still be IDLE");

	/* test update orientation without arm */
	inputs.armed = 0;
	set_elevation(inputs.orientation, simple_state_cfg.T_OA);
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should still be IDLE");

	/* test update orientation and arm */
	put_state_armed(&inputs);
}

/**
 * @brief An arm attempt with the flight log offline enters and holds ERROR.
 *
 * With arm and orientation both satisfied but log_ready = 0, the machine
 * must go to SM_ERROR with reason SM_ERR_LOG_OFFLINE.  The vehicle must
 * never fly (or fire recovery devices) a mission it cannot record, and the failure
 * must be surfaced through the error callback (LED/buzzer in the app)
 * rather than silently staying in IDLE.  While the callback reports the
 * error as unmitigated the state holds; disarming releases it to IDLE,
 * and once log_ready is high a fresh arm attempt succeeds.
 */
ZTEST(simple_state_tests, test_arm_with_log_offline_holds_error)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	last_error_reason = SM_ERR_UNKNOWN;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.log_ready = 0,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Arm conditions met but logging offline: must error, not arm. */
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR,
		      "Arm attempt with flight log offline must enter ERROR");
	zassert_equal(last_error_reason, SM_ERR_LOG_OFFLINE,
		      "Error callback must receive SM_ERR_LOG_OFFLINE");
	zassert_true(error_handler_call_count > 0,
		     "Error callback must be invoked");

	/* Holds ERROR while the condition persists (callback keeps failing),
	 * so the LED error pattern stays visible in the field.
	 */
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR,
		      "Must hold ERROR while the flight log stays offline");

	/* Operator acknowledges by disarming. */
	inputs.armed = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Disarming must release ERROR back to IDLE");

	/* Logging restored: a fresh arm attempt succeeds. */
	inputs.armed = 1;
	inputs.log_ready = 1;
	inputs.calibrated = 1;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED,
		      "Should arm once the flight log is back online and calibrated");
}

/**
 * @brief An arm attempt while the flight log is busy waits, it does not error.
 */
ZTEST(simple_state_tests, test_arm_with_log_busy_waits_then_arms)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	last_error_reason = SM_ERR_UNKNOWN;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.log_ready = 1,
		.log_busy = 1,
		.calibrated = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Every arm condition met except the recorder being free. */
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Must stay IDLE while the flight log is busy");
	zassert_equal(error_handler_call_count, 0,
		      "A busy flight log is not an error condition");

	/* Holds and keeps not erroring for as long as it takes. */
	sm_update(&inputs);
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Must keep waiting while the flight log stays busy");
	zassert_equal(error_handler_call_count, 0,
		      "A busy flight log is not an error condition");

	/* Conversion done: the deferred arm goes through on its own, with no
	 * operator action and no intervening disarm.
	 */
	inputs.log_busy = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED,
		      "Should arm once the conversion has released the log");
}

/**
 * @brief A busy flight log must not mask a genuinely offline one.
 */
ZTEST(simple_state_tests, test_log_busy_does_not_mask_log_offline)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	last_error_reason = SM_ERR_UNKNOWN;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.log_ready = 0,
		.log_busy = 1,
		.calibrated = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
	};

	/* Busy wins while it lasts: no error yet. */
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Must wait rather than error while the log is busy");
	zassert_equal(error_handler_call_count, 0,
		      "Must not error while the flight log is merely busy");

	/* Conversion finished but the recorder is offline: now it must error. */
	inputs.log_busy = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR,
		      "An offline flight log must still refuse the arm");
	zassert_equal(last_error_reason, SM_ERR_LOG_OFFLINE,
		      "Error callback must receive SM_ERR_LOG_OFFLINE");
}

/**
 * @brief A flight-log dropout while ARMED (pre-boost) aborts to ERROR.
 *
 * Covers the ARM-time failure path: the recorder is opened on the
 * IDLE->ARMED transition, and if that open fails log_ready goes low on the
 * next update.  Still on the pad, the machine must abort through the error
 * path (signalling the operator via the callback) rather than sit armed
 * without a recording; disarming releases it to IDLE.
 */
ZTEST(simple_state_tests, test_armed_aborts_to_error_when_log_drops)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	last_error_reason = SM_ERR_UNKNOWN;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_armed(&inputs);

	inputs.log_ready = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR,
		      "ARMED must abort to ERROR when the flight log goes "
		      "offline pre-boost");
	zassert_equal(last_error_reason, SM_ERR_LOG_OFFLINE,
		      "Error callback must receive SM_ERR_LOG_OFFLINE");

	inputs.armed = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Disarming must release ERROR back to IDLE");
}

/**
 * @brief From BOOST onward a flight-log dropout must NOT abort the flight.
 *
 * Once airborne, losing the recorder is a data loss, not a flight abort:
 * the state machine must keep sequencing recovery events regardless of
 * log_ready.
 */
ZTEST(simple_state_tests, test_boost_ignores_log_dropout)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_boost(&inputs);

	inputs.log_ready = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BOOST,
		      "BOOST must not react to a flight-log dropout");

	/* The normal BOOST -> BURNOUT transition still works. */
	inputs.acceleration = simple_state_cfg.T_BB - 1.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BURNOUT,
		      "Flight sequencing must continue with the log offline");
}

/**
 * @brief A flight-log dropout while IDLE is waiting on calibration aborts
 *        to ERROR.
 *
 * Mirrors test_armed_aborts_to_error_when_log_drops, but for the window
 * where arm conditions are otherwise met and the machine is waiting on
 * attitude calibration to finish (still SM_IDLE, since calibration runs
 * in the background there): the vehicle is just as exposed during that
 * wait as it is once fully armed, so a log dropout must also abort
 * through the error path rather than silently keep waiting.
 */
ZTEST(simple_state_tests, test_idle_aborts_to_error_when_log_drops_while_waiting_for_calibration)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	last_error_reason = SM_ERR_UNKNOWN;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.log_ready = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
		/* .calibrated left 0: arm conditions met, still waiting. */
	};

	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "Should stay IDLE, waiting on calibration");

	inputs.log_ready = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR,
		      "Must abort to ERROR when the flight log goes offline while waiting to arm");
	zassert_equal(last_error_reason, SM_ERR_LOG_OFFLINE,
		      "Error callback must receive SM_ERR_LOG_OFFLINE");

	inputs.armed = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Disarming must release ERROR back to IDLE");
}

/**
 * @brief IDLE only advances to ARMED once in->calibrated is set.
 *
 * Recovery must not go live until attitude calibration has actually
 * finished, so the state machine must stay in IDLE across repeated
 * updates -- even with arm conditions otherwise met -- until the
 * caller reports calibrated = 1.
 */
ZTEST(simple_state_tests, test_idle_waits_for_calibrated_flag)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.log_ready = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Must stay IDLE until calibrated becomes true");

	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE,
		      "Must stay IDLE until calibrated becomes true");

	inputs.calibrated = 1;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED,
		      "Should transition to ARMED once calibrated");
}

/**
 * @brief Test Simple State Updates in ARMED
 *
 * This test verifies the simple state update mechanism in ARMED
 *
 */
ZTEST(simple_state_tests, test_state_armed)
{
	struct sm_inputs inputs = {
		.armed = 0,
		.orientation = ORIENT(0),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* test setup case */
	zassert_equal(sm_get_state(), SM_IDLE, "Initial state should be IDLE");

	/* bring to armed */
	put_state_armed(&inputs);

	/* test update disarm */
	inputs.armed = 0.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should now be IDLE");

	/* test update disarm via orientation */
	put_state_armed(&inputs);

	set_elevation(inputs.orientation, simple_state_cfg.T_OI - 1.0);
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should now be IDLE");

	/* test update to boost (fail -> accel) */
	put_state_armed(&inputs);

	inputs.acceleration = simple_state_cfg.T_AB - 1.0;
	inputs.altitude = simple_state_cfg.T_H;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	k_sleep(K_MSEC(simple_state_cfg.DT_AB));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	/* test update to boost (fail -> altitude) */
	put_state_armed(&inputs);

	inputs.acceleration = simple_state_cfg.T_AB;
	inputs.altitude = simple_state_cfg.T_H - 1.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	k_sleep(K_MSEC(simple_state_cfg.DT_AB));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	/* test update to boost */
	put_state_armed(&inputs);

	inputs.acceleration = simple_state_cfg.T_AB;
	inputs.altitude = simple_state_cfg.T_H;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	k_sleep(K_MSEC(simple_state_cfg.DT_AB));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BOOST, "State should now be BOOST");
}

/**
 * @brief Test BOOST -> BURNOUT transition
 *
 * Verifies that BOOST transitions to BURNOUT when acceleration drops
 * below T_BB, and stays in BOOST otherwise.
 */
ZTEST(simple_state_tests, test_state_boost)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_boost(&inputs);

	/* stays in BOOST when acceleration >= T_BB */
	inputs.acceleration = simple_state_cfg.T_BB;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BOOST, "State should still be BOOST");

	inputs.acceleration = simple_state_cfg.T_BB + 10.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BOOST, "State should still be BOOST");

	/* transitions to BURNOUT when acceleration < T_BB */
	inputs.acceleration = simple_state_cfg.T_BB - 1.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BURNOUT, "State should now be BURNOUT");
}

/**
 * @brief Test BURNOUT -> APOGEE transition
 *
 * Verifies that BURNOUT transitions to APOGEE when velocity <= 0 and
 * altitude is decreasing. Stays in BURNOUT otherwise.
 */
ZTEST(simple_state_tests, test_state_burnout)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_burnout(&inputs);

	/* stays in BURNOUT with positive velocity */
	inputs.altitude = 500.0;
	inputs.velocity = 5.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BURNOUT, "State should still be BURNOUT");

	/* stays in BURNOUT with velocity=0 but altitude still rising */
	inputs.altitude = 600.0;
	inputs.velocity = 0.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BURNOUT, "State should still be BURNOUT");

	/* transitions to APOGEE: velocity <= 0 AND altitude < previous */
	inputs.altitude = 599.0;
	inputs.velocity = 0.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_APOGEE, "State should now be APOGEE");
}

/**
 * @brief Test APOGEE -> MAIN transition
 *
 * Verifies that APOGEE transitions to MAIN when altitude drops below T_M.
 * Stays in APOGEE when altitude is above T_M.
 */
ZTEST(simple_state_tests, test_state_apogee)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_apogee(&inputs);

	/* stays in APOGEE when altitude >= T_M */
	inputs.altitude = simple_state_cfg.T_M;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_APOGEE, "State should still be APOGEE");

	inputs.altitude = simple_state_cfg.T_M + 100.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_APOGEE, "State should still be APOGEE");

	/* transitions to MAIN when altitude < T_M */
	inputs.altitude = simple_state_cfg.T_M - 1.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_MAIN, "State should now be MAIN");
}

/**
 * @brief Test APOGEE -> ERROR on timeout
 *
 * Verifies that APOGEE transitions to ERROR when the TO_A timeout expires
 * while altitude stays above T_M.
 */
ZTEST(simple_state_tests, test_state_apogee_timeout)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_apogee(&inputs);

	/* keep altitude above T_M so no normal transition occurs */
	inputs.altitude = simple_state_cfg.T_M + 100.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_APOGEE, "State should still be APOGEE");

	/* wait for TO_A timeout to expire */
	k_sleep(K_MSEC(simple_state_cfg.TO_A));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR, "State should now be ERROR");
}

/**
 * @brief Test MAIN -> REDUNDANT transition
 *
 * Verifies that MAIN transitions to REDUNDANT when TO_M timer expires.
 *
 */
ZTEST(simple_state_tests, test_state_main_redundant)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Reach MAIN through normal flight path */
	put_state_main(&inputs);

	/* wait for TO_M timeout to expire */
	sm_update(&inputs);  // unchanged inputs
	k_sleep(K_MSEC(simple_state_cfg.TO_M));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_REDUNDANT, "State should be REDUNDANT");
	zassert_true(error_handler_call_count == 0, "Error handler should not have been called");
}

/**
 * @brief Test REDUNDANT -> LANDED transition
 *
 * Verifies that REDUNDANT transitions to LANDED when velocity stays
 * at or below T_L for DT_L duration. Verifies timer reset when velocity
 * rises above T_L.
 */
ZTEST(simple_state_tests, test_state_redundand_landed)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Reach REDUNDANT through normal flight path */
	put_state_redundant(&inputs);

	/* wait for TO_M timeout to expire */
	inputs.velocity = simple_state_cfg.T_L;
	sm_update(&inputs);
	k_sleep(K_MSEC(simple_state_cfg.DT_L));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_LANDED, "State should be LANDED");
	zassert_true(error_handler_call_count == 0, "Error handler should not have been called");
}

/**
 * @brief Test REDUNDANT -> ERROR on timeout
 *
 * Verifies that REDUNDANT transitions to ERROR when the TO_R timeout
 * expires while landing conditions are not met.
 */
ZTEST(simple_state_tests, test_state_redundand_timeout)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Reach REDUNDANT through normal flight path */
	put_state_redundant(&inputs);

	/* Let REDUNDANT timeout to ERROR (this starts TO_R) */
	inputs.velocity = simple_state_cfg.T_L + 1.0;
	k_sleep(K_MSEC(simple_state_cfg.TO_R));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR, "State should be ERROR");
	zassert_true(error_handler_call_count > 0, "Error handler should have been called");
}

/**
 * @brief Test disarm override from BOOST state
 *
 * Verifies that setting armed=0 transitions back to IDLE from BOOST.
 */
ZTEST(simple_state_tests, test_disarm_from_boost)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_boost(&inputs);

	inputs.armed = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should be IDLE after disarm");
}

/**
 * @brief Test disarm override from BURNOUT state
 *
 * Verifies that setting armed=0 transitions back to IDLE from BURNOUT.
 */
ZTEST(simple_state_tests, test_disarm_from_burnout)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_burnout(&inputs);

	inputs.armed = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should be IDLE after disarm");
}

/**
 * @brief Test disarm override from APOGEE state
 *
 * Verifies that setting armed=0 transitions back to IDLE from APOGEE.
 */
ZTEST(simple_state_tests, test_disarm_from_apogee)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_apogee(&inputs);

	inputs.armed = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should be IDLE after disarm");
}

/**
 * @brief Test ERROR state invokes error handler repeatedly
 *
 * Verifies that updating in ERROR state keeps calling the error handler.
 */
ZTEST(simple_state_tests, test_state_error)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -EIO;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Reach ERROR via APOGEE timeout */
	put_state_apogee(&inputs);
	inputs.altitude = simple_state_cfg.T_M + 100.0;
	k_sleep(K_MSEC(simple_state_cfg.TO_A));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR, "State should be ERROR");

	int count_after_error = error_handler_call_count;

	/* Additional updates in ERROR keep calling the handler */
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR, "State should still be ERROR");
	zassert_true(error_handler_call_count > count_after_error,
		     "Error handler should be called again");
}

/**
 * @brief Test ERROR -> IDLE recovery
 *
 * Verifies that when the error handler returns 0 (mitigated), the state
 * machine transitions back to IDLE.
 */
ZTEST(simple_state_tests, test_state_error_recovery)
{
	struct sm_error_handling_args err_args = {
		.cb = &mock_error_handler,
		.args = NULL,
	};

	error_handler_call_count = 0;
	mock_error_handler_rc = -5;
	sm_deinit();
	sm_init(&simple_state_cfg, &err_args);

	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	/* Reach ERROR via APOGEE timeout, handler still failing */
	put_state_apogee(&inputs);
	inputs.altitude = simple_state_cfg.T_M + 100.0;
	k_sleep(K_MSEC(simple_state_cfg.TO_A));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ERROR, "State should be ERROR");

	/* Handler now reports recovery; SM must return to IDLE */
	mock_error_handler_rc = 0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_IDLE, "State should recover to IDLE");
}

/**
 * @brief Test LANDED is an end state
 *
 * Verifies that LANDED state does not transition regardless of inputs.
 * Note: This test cannot reach LANDED through normal flow because
 * the TO_M timer is not started in the APOGEE -> MAIN transition.
 * See test_state_redundand_landed for details.
 */

/**
 * @brief Test ARMED -> BOOST timer resets when conditions drop
 *
 * Verifies that the DT_AB timer resets if conditions are no longer
 * met before the timer expires, requiring the full duration again.
 */
ZTEST(simple_state_tests, test_armed_boost_timer_reset)
{
	struct sm_inputs inputs = {
		.armed = 1,
		.orientation = ORIENT(simple_state_cfg.T_OA),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_armed(&inputs);

	/* start conditions for boost */
	inputs.acceleration = simple_state_cfg.T_AB;
	inputs.altitude = simple_state_cfg.T_H;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	/* wait half the timer, then drop conditions */
	k_sleep(K_MSEC(simple_state_cfg.DT_AB / 2));
	inputs.acceleration = 0.0;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED after timer reset");

	/* re-assert conditions, need full duration again */
	inputs.acceleration = simple_state_cfg.T_AB;
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_ARMED, "State should still be ARMED");

	k_sleep(K_MSEC(simple_state_cfg.DT_AB));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_BOOST, "State should now be BOOST");
}

/**
 * @brief Test sm_inflight() classification per state
 *
 * BOOST through REDUNDANT are the in-flight states.  The pad states
 * (IDLE, ARMED), LANDED and ERROR must all report "not in flight".
 */
ZTEST(simple_state_tests, test_inflight_classification)
{
	static const struct {
		enum sm_state state;
		bool inflight;
	} cases[] = {
		{ SM_IDLE,	false },
		{ SM_ARMED,	false },
		{ SM_BOOST,	true  },
		{ SM_BURNOUT,	true  },
		{ SM_APOGEE,	true  },
		{ SM_MAIN,	true  },
		{ SM_REDUNDANT,	true  },
		{ SM_LANDED,	false },
		{ SM_ERROR,	false },
	};

	zassert_false(sm_inflight(), "Freshly initialized SM should not be in flight");

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		sm_update_force(cases[i].state);
		zassert_equal(sm_inflight(), cases[i].inflight,
			      "sm_inflight() wrong for %s",
			      sm_state_str(cases[i].state));
	}
}

/**
 * @brief Test sm_inflight() over a full flight sequence
 *
 * Same classification as test_inflight_classification, but reached
 * through the real transitions rather than forced states.
 */
ZTEST(simple_state_tests, test_inflight_over_flight_sequence)
{
	struct sm_inputs inputs = {
		.armed = 0,
		.orientation = ORIENT(0),
		.acceleration = 0.0,
		.velocity = 0.0,
		.altitude = 0.0,
	};

	put_state_armed(&inputs);
	zassert_false(sm_inflight(), "ARMED is still on the pad");

	put_state_redundant(&inputs);
	zassert_true(sm_inflight(), "REDUNDANT is in flight");

	/* Landing: velocity below T_L asserted for DT_L */
	inputs.velocity = simple_state_cfg.T_L - 1.0;
	sm_update(&inputs);
	k_sleep(K_MSEC(simple_state_cfg.DT_L));
	sm_update(&inputs);
	zassert_equal(sm_get_state(), SM_LANDED, "State should be LANDED");
	zassert_false(sm_inflight(), "LANDED is no longer in flight");
}
