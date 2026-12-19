/**
 * @file image.c
 * @brief Tests for the firmware image arm gate (state_image.c).
 *
 * The boot trailers are real MCUboot trailers on qemu_x86's sim flash,
 * written with bootutil itself, so the gate reads them through the same
 * boot_is_img_confirmed() / mcuboot_swap_type() calls as on hardware.  Only
 * the unreadable case is injected, by wrapping boot_read_swap_state() at link
 * time (see CMakeLists.txt).
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <zephyr/dfu/mcuboot.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/ztest.h>

#include <bootutil/bootutil_public.h>

#include <aurora/lib/state/audit.h>
#include <aurora/lib/state/image.h>
#include <aurora/lib/state/state.h>

#define SLOT0_ID PARTITION_ID(slot0_partition)
#define SLOT1_ID PARTITION_ID(slot1_partition)

/** sim flash erase block on qemu_x86, holds the whole boot trailer */
#define TRAILER_BLOCK 1024

static const struct sm_thresholds cfg = {
	.T_AB = 30, .T_H = 50, .T_BB = 15, .T_M = 200, .T_L = 2,
	.T_OA = 85, .T_OI = 70, .N_OI = 1,
	.DT_AB = 100, .DT_L = 150,
	.TO_A = 200, .TO_M = 150, .TO_R = 250,
};

/*-----------------------------------------------------------
 * Boot status fixtures
 *----------------------------------------------------------*/

static bool fail_trailer_read;

int __real_boot_read_swap_state(const struct flash_area *fa, struct boot_swap_state *state);

/* Linked in place of boot_read_swap_state() (-Wl,--wrap). */
int __wrap_boot_read_swap_state(const struct flash_area *fa, struct boot_swap_state *state)
{
	if (fail_trailer_read) {
		return -EIO;
	}

	return __real_boot_read_swap_state(fa, state);
}

static void erase_slot(int id)
{
	const struct flash_area *fa;

	zassert_ok(flash_area_open(id, &fa));
	zassert_ok(flash_area_erase(fa, 0, fa->fa_size));
	flash_area_close(fa);
}

/** @brief The image in slot 1 is swapped in by the next reset. */
static void mark_pending(bool permanent)
{
	zassert_ok(boot_request_upgrade(permanent ? BOOT_UPGRADE_PERMANENT : BOOT_UPGRADE_TEST));
}

/**
 * @brief The running image is on trial, as right after MCUboot swapped it in.
 *
 * A test swap leaves the primary trailer with the magic set and image_ok
 * unset.  bootutil has no public call that writes only the magic, so let it
 * write a trailer into slot 1 and move that block to slot 0.
 */
static void mark_unconfirmed(void)
{
	static uint8_t block[TRAILER_BLOCK];
	const struct flash_area *s0;
	const struct flash_area *s1;

	mark_pending(false);

	zassert_ok(flash_area_open(SLOT0_ID, &s0));
	zassert_ok(flash_area_open(SLOT1_ID, &s1));
	zassert_equal(s0->fa_size, s1->fa_size, "slots differ in size");

	zassert_ok(flash_area_read(s1, s1->fa_size - TRAILER_BLOCK, block, sizeof(block)));
	zassert_ok(flash_area_erase(s0, s0->fa_size - TRAILER_BLOCK, TRAILER_BLOCK));
	zassert_ok(flash_area_write(s0, s0->fa_size - TRAILER_BLOCK, block, sizeof(block)));
	zassert_ok(flash_area_erase(s1, s1->fa_size - TRAILER_BLOCK, TRAILER_BLOCK));

	flash_area_close(s1);
	flash_area_close(s0);

	zassert_false(boot_is_img_confirmed(), "fixture: image should be on trial");
}

/*-----------------------------------------------------------
 * State machine helpers
 *----------------------------------------------------------*/

static void arm_inputs(struct sm_inputs *in)
{
	memset(in, 0, sizeof(*in));
	in->armed = 1;
	in->log_ready = 1;
	in->calibrated = 1;
	/* elevation T_OA, see main.c */
	in->orientation[1] = 90.0 - cfg.T_OA;
}

static void update_n(struct sm_inputs *in, int n)
{
	for (int i = 0; i < n; i++) {
		sm_update(in);
	}
}

static uint32_t count_events(enum sm_event_id id)
{
	struct sm_audit_entry e;
	uint32_t n = 0;

	for (uint32_t i = 0; i < sm_audit_count(); i++) {
		if (sm_audit_get(i, &e) == 0 && e.type == SM_AUDIT_EVENT && e.event == id) {
			n++;
		}
	}

	return n;
}

/** @brief Fly from IDLE to MAIN, calling @p spoil once BOOST is reached. */
static void fly_to_main(void (*spoil)(void))
{
	struct sm_inputs in;

	arm_inputs(&in);
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ARMED);

	in.acceleration = cfg.T_AB;
	in.altitude = cfg.T_H;
	sm_update(&in);
	k_sleep(K_MSEC(cfg.DT_AB));
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_BOOST);

	spoil();

	in.acceleration = cfg.T_BB - 1.0;
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_BURNOUT, "image status changed the flight");

	in.altitude = 1000.0;
	in.velocity = 10.0;
	sm_update(&in);
	in.altitude = 999.0;
	in.velocity = 0.0;
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_APOGEE, "image status changed the flight");

	in.altitude = cfg.T_M - 1.0;
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_MAIN, "image status changed the flight");
}

/*-----------------------------------------------------------
 * Fixture
 *----------------------------------------------------------*/

static void image_before(void *fixture)
{
	ARG_UNUSED(fixture);

	fail_trailer_read = false;
	erase_slot(SLOT0_ID);
	erase_slot(SLOT1_ID);
	sm_audit_clear();
	sm_init(&cfg, NULL);
}

static void image_after(void *fixture)
{
	ARG_UNUSED(fixture);

	sm_image_release();
	sm_deinit();
	fail_trailer_read = false;
	erase_slot(SLOT0_ID);
	erase_slot(SLOT1_ID);
	(void)sm_image_refresh();
}

ZTEST_SUITE(state_image, NULL, NULL, image_before, image_after, NULL);

/*-----------------------------------------------------------
 * Tests
 *----------------------------------------------------------*/

/** A board flashed over USB has an empty trailer: confirmed, and it arms. */
ZTEST(state_image, test_blank_trailer_arms)
{
	struct sm_inputs in;

	zassert_equal(sm_image_status(), SM_IMAGE_CONFIRMED);

	arm_inputs(&in);
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ARMED);
	zassert_equal(count_events(SM_EV_ARM_REFUSED_IMAGE), 0);
}

ZTEST(state_image, test_unconfirmed_refuses_until_confirmed)
{
	struct sm_inputs in;

	mark_unconfirmed();
	zassert_equal(sm_image_refresh(), SM_IMAGE_UNCONFIRMED);

	arm_inputs(&in);
	update_n(&in, 5);
	zassert_equal(sm_get_state(), SM_IDLE, "armed on an unconfirmed image");
	zassert_equal(count_events(SM_EV_ARM_REFUSED_IMAGE), 1,
		      "refusal should be recorded once, not per update");

	zassert_ok(boot_write_img_confirmed());
	zassert_equal(sm_image_refresh(), SM_IMAGE_CONFIRMED);

	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ARMED, "confirmed image should arm");
}

ZTEST(state_image, test_test_swap_pending_refuses)
{
	struct sm_inputs in;

	mark_pending(false);
	zassert_equal(sm_image_refresh(), SM_IMAGE_PENDING);

	arm_inputs(&in);
	update_n(&in, 3);
	zassert_equal(sm_get_state(), SM_IDLE, "armed with a swap pending");
	zassert_equal(count_events(SM_EV_ARM_REFUSED_IMAGE), 1);

	/* Cancelling the swap (what a new upload over the slot does) lets it
	 * arm again.
	 */
	erase_slot(SLOT1_ID);
	zassert_equal(sm_image_refresh(), SM_IMAGE_CONFIRMED);
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ARMED);
}

ZTEST(state_image, test_permanent_swap_pending_refuses)
{
	struct sm_inputs in;

	mark_pending(true);
	zassert_equal(sm_image_refresh(), SM_IMAGE_PENDING);

	arm_inputs(&in);
	update_n(&in, 3);
	zassert_equal(sm_get_state(), SM_IDLE, "armed with a swap pending");
}

ZTEST(state_image, test_unreadable_status_refuses)
{
	struct sm_inputs in;

	fail_trailer_read = true;
	zassert_equal(sm_image_refresh(), SM_IMAGE_UNKNOWN);

	arm_inputs(&in);
	update_n(&in, 3);
	zassert_equal(sm_get_state(), SM_IDLE, "armed without knowing the image status");
	zassert_equal(count_events(SM_EV_ARM_REFUSED_IMAGE), 1);

	fail_trailer_read = false;
	zassert_equal(sm_image_refresh(), SM_IMAGE_CONFIRMED);
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ARMED);
}

/** A new refusal reason is logged again; the same one is not. */
ZTEST(state_image, test_refusal_recorded_per_reason)
{
	struct sm_inputs in;

	arm_inputs(&in);

	mark_pending(false);
	(void)sm_image_refresh();
	update_n(&in, 3);

	fail_trailer_read = true;
	(void)sm_image_refresh();
	update_n(&in, 3);

	zassert_equal(sm_get_state(), SM_IDLE);
	zassert_equal(count_events(SM_EV_ARM_REFUSED_IMAGE), 2);
}

/** The status is cached: changing flash alone does not open the gate. */
ZTEST(state_image, test_status_is_cached)
{
	struct sm_inputs in;

	mark_pending(false);
	zassert_equal(sm_image_refresh(), SM_IMAGE_PENDING);

	erase_slot(SLOT1_ID);
	zassert_equal(sm_image_status(), SM_IMAGE_PENDING, "status read without refresh");

	arm_inputs(&in);
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_IDLE);
}

/** An image command in progress holds the machine in IDLE, silently. */
ZTEST(state_image, test_hold_blocks_arming)
{
	struct sm_inputs in;

	sm_image_hold();

	arm_inputs(&in);
	update_n(&in, 3);
	zassert_equal(sm_get_state(), SM_IDLE, "armed during an image command");
	zassert_equal(count_events(SM_EV_ARM_REFUSED_IMAGE), 0, "a hold is not a refusal");

	sm_image_release();
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_ARMED);
}

/** Releasing a hold re-reads flash: a command that marked an image keeps
 *  the gate closed.
 */
ZTEST(state_image, test_release_refreshes)
{
	struct sm_inputs in;

	sm_image_hold();
	mark_pending(false);
	sm_image_release();
	zassert_equal(sm_image_status(), SM_IMAGE_PENDING);

	arm_inputs(&in);
	sm_update(&in);
	zassert_equal(sm_get_state(), SM_IDLE);
}

/* From BOOST on, none of it may change anything. */

static void spoil_unconfirmed(void)
{
	mark_unconfirmed();
	zassert_equal(sm_image_refresh(), SM_IMAGE_UNCONFIRMED);
}

static void spoil_pending(void)
{
	mark_pending(false);
	zassert_equal(sm_image_refresh(), SM_IMAGE_PENDING);
}

static void spoil_unknown(void)
{
	fail_trailer_read = true;
	zassert_equal(sm_image_refresh(), SM_IMAGE_UNKNOWN);
}

static void spoil_hold(void)
{
	sm_image_hold();
}

ZTEST(state_image, test_in_flight_unconfirmed_ignored)
{
	fly_to_main(spoil_unconfirmed);
}

ZTEST(state_image, test_in_flight_pending_ignored)
{
	fly_to_main(spoil_pending);
}

ZTEST(state_image, test_in_flight_unknown_ignored)
{
	fly_to_main(spoil_unknown);
}

ZTEST(state_image, test_in_flight_hold_ignored)
{
	fly_to_main(spoil_hold);
}

ZTEST(state_image, test_status_names)
{
	zassert_str_equal(sm_image_status_str(SM_IMAGE_CONFIRMED), "confirmed");
	zassert_str_equal(sm_image_status_str(SM_IMAGE_UNCONFIRMED), "unconfirmed");
	zassert_str_equal(sm_image_status_str(SM_IMAGE_PENDING), "pending");
	zassert_str_equal(sm_image_status_str(SM_IMAGE_UNKNOWN), "unknown");
}
