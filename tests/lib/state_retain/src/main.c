/**
 * @file main.c
 * @brief A watchdog reset may only restore a vehicle that was armed on the pad.
 *
 * A reset is simulated by calling sm_init() again without sm_deinit(), so that
 * the retained record survives. The reset cause is fixed for each build.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/ztest.h>

#include <aurora/lib/state/retain.h>
#include <aurora/lib/state/state.h>

#if defined(CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE)
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>
#include <aurora/lib/state/image.h>
#endif /* CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE */

#define RBF_PIN 5

static const struct sm_thresholds cfg = {
	.T_AB = 30, .T_H = 50, .T_BB = 15, .T_M = 200, .T_L = 2,
	.T_OA = 85, .T_OI = 30, .N_OI = 10,
	.DT_AB = 50, .DT_L = 500,
	.TO_A = 1000, .TO_M = 1000, .TO_R = 1000,
};

static const uint32_t calibration = 0xCA11B7A7;

int z_impl_hwinfo_get_reset_cause(uint32_t *cause)
{
#if defined(TEST_POWER_ON_RESET)
	*cause = RESET_POR;
#else
	*cause = RESET_WATCHDOG;
#endif
	return 0;
}

static int hold_error(enum sm_error_reason reason, void *args)
{
	ARG_UNUSED(reason);
	ARG_UNUSED(args);
	return -EIO;
}

static struct sm_error_handling_args err = { .cb = hold_error };

/** @brief Install (safe) or pull (armed) the remove-before-flight pin. */
static void set_rbf(bool installed)
{
#if defined(CONFIG_AURORA_STATE_MACHINE_RBF)
	const struct device *gpio = DEVICE_DT_GET(DT_NODELABEL(gpio0));

	zassert_ok(gpio_emul_input_set(gpio, RBF_PIN, installed ? 1 : 0));
	k_sleep(K_MSEC(2 * CONFIG_AURORA_STATE_MACHINE_RBF_DEBOUNCE_MS));
#else
	ARG_UNUSED(installed);
#endif
}

static void reset_board(void)
{
	sm_init(&cfg, &err);
}

static void expect_not_restored(const char *what)
{
	zassert_equal(sm_get_state(), SM_IDLE, "%s: started in %s", what,
		      sm_state_str(sm_get_state()));
	zassert_false(sm_retain_recovered(), "%s: reported as recovered", what);
}

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	sm_retain_invalidate();
	reset_board();
	zassert_ok(sm_retain_save_blob(&calibration, sizeof(calibration)));
	set_rbf(true);
	set_rbf(false);
}

static void after(void *fixture)
{
	ARG_UNUSED(fixture);
	sm_deinit();
}

ZTEST_SUITE(state_retain, NULL, NULL, before, after, NULL);

#if defined(TEST_POWER_ON_RESET)

/** Turning the power off and on has to be a reliable way to disarm. */
ZTEST(state_retain, test_power_on_never_restores)
{
	for (int state = SM_IDLE; state <= SM_ERROR; state++) {
		sm_update_force(state);
		reset_board();
		expect_not_restored(sm_state_str(state));
	}
}

#else

/** @brief The whole record has to be gone, including the calibration. */
static void expect_record_discarded(const char *what)
{
	uint32_t loaded;

	zassert_equal(sm_retain_load_blob(&loaded, sizeof(loaded)), -ENOENT,
		      "%s: the calibration is still there", what);
}

/** @brief Arm on the pad through the normal transition. */
static void arm(struct sm_inputs *in)
{
	*in = (struct sm_inputs){
		.armed = 1, .log_ready = 1, .calibrated = 1,
	};
	sm_update(in);
	zassert_equal(sm_get_state(), SM_ARMED);
}

ZTEST(state_retain, test_armed_is_restored)
{
	struct sm_inputs in;
	uint32_t loaded = 0;

	arm(&in);
	reset_board();

	zassert_equal(sm_get_state(), SM_ARMED);
	zassert_true(sm_retain_recovered());
	zassert_ok(sm_retain_load_blob(&loaded, sizeof(loaded)));
	zassert_equal(loaded, calibration);
	zassert_equal(sm_get_armed(), 1);
}

ZTEST(state_retain, test_armed_is_restored_repeatedly)
{
	struct sm_inputs in;

	arm(&in);
	for (int i = 1; i <= 3; i++) {
		reset_board();
		zassert_equal(sm_get_state(), SM_ARMED);
		zassert_equal(sm_retain_recovery_count(), i);
	}
}

/** Nothing after liftoff may be restored, and neither may the landing. */
ZTEST(state_retain, test_nothing_after_liftoff_is_restored)
{
	const enum sm_state states[] = {
		SM_BOOST, SM_BURNOUT, SM_APOGEE, SM_MAIN, SM_REDUNDANT, SM_LANDED,
	};

	ARRAY_FOR_EACH(states, i) {
		sm_update_force(SM_ARMED);
		zassert_ok(sm_retain_save_blob(&calibration, sizeof(calibration)));
		sm_update_force(states[i]);

		reset_board();
		expect_not_restored(sm_state_str(states[i]));
		expect_record_discarded(sm_state_str(states[i]));

		/* A second reset must not find anything older, either. */
		reset_board();
		expect_not_restored("second reset");
	}
}

/** A real liftoff has to replace the retained ARMED state. */
ZTEST(state_retain, test_liftoff_replaces_armed)
{
	struct sm_inputs in;

	arm(&in);
	in.acceleration = cfg.T_AB;
	in.altitude = cfg.T_H;
	sm_update(&in);
	k_sleep(K_MSEC(2 * cfg.DT_AB));
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_BOOST);

	reset_board();
	expect_not_restored("BOOST");
}

/**
 * ARMED -> ERROR disarms the recovery, and someone may be on the way to the
 * rocket. A reset must not arm it again.
 */
ZTEST(state_retain, test_error_while_armed_is_not_restored)
{
	struct sm_inputs in;

	arm(&in);
	in.log_ready = 0;
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ERROR);

	reset_board();
	expect_not_restored("ERROR");
}

ZTEST(state_retain, test_disarmed_is_not_restored)
{
	struct sm_inputs in;

	arm(&in);
	in.armed = 0;
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_IDLE);

	reset_board();
	zassert_equal(sm_get_state(), SM_IDLE);
	zassert_false(sm_retain_recovered());
}

#if defined(CONFIG_AURORA_STATE_MACHINE_RBF)

/** The pin was installed during the reset: it decides. */
ZTEST(state_retain, test_installed_pin_prevents_restoring)
{
	struct sm_inputs in;

	arm(&in);
	set_rbf(true);
	reset_board();

	expect_not_restored("pin installed");
	zassert_equal(sm_get_armed(), 0);
}

#endif /* CONFIG_AURORA_STATE_MACHINE_RBF */

#if defined(CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE)

static void erase_slot1(void)
{
	const struct flash_area *fa;

	zassert_ok(flash_area_open(PARTITION_ID(slot1_partition), &fa));
	zassert_ok(flash_area_erase(fa, 0, fa->fa_size));
	flash_area_close(fa);
}

/**
 * Restoring ARMED is an arming too: with a swap pending since the vehicle
 * armed, the next watchdog reset would swap firmware, so it must stay in
 * IDLE.  The flight lock keeps image commands away from an armed vehicle, so
 * the image is marked behind the state machine's back here.
 */
ZTEST(state_retain, test_pending_image_prevents_restoring)
{
	struct sm_inputs in;

	erase_slot1();
	zassert_equal(sm_image_refresh(), SM_IMAGE_CONFIRMED);

	arm(&in);
	zassert_ok(boot_request_upgrade(BOOT_UPGRADE_TEST));
	reset_board();

	expect_not_restored("swap pending");
	expect_record_discarded("swap pending");
	zassert_equal(sm_image_status(), SM_IMAGE_PENDING);

	erase_slot1();
	(void)sm_image_refresh();
}

/** The same image, still confirmed: recovered as before. */
ZTEST(state_retain, test_confirmed_image_is_restored)
{
	struct sm_inputs in;

	erase_slot1();

	arm(&in);
	reset_board();

	zassert_equal(sm_image_status(), SM_IMAGE_CONFIRMED);
	zassert_equal(sm_get_state(), SM_ARMED);
	zassert_true(sm_retain_recovered());
}

#endif /* CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE */
#endif /* TEST_POWER_ON_RESET */
