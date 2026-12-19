/**
 * @file state_image.c
 * @brief Keep the vehicle from arming while MCUboot could swap images.
 *
 * See include/aurora/lib/state/image.h.  The boot status is read from flash
 * into a cache at sm_init() and after each image management command; the
 * flight loop only ever reads the cache.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/devicetree.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/atomic.h>

#include <bootutil/bootutil_public.h>

#include <aurora/lib/state/image.h>
#include <aurora/lib/state/state.h>
#include "state_internal.h"

LOG_MODULE_DECLARE(state_machine, CONFIG_STATE_MACHINE_LOG_LEVEL);

/* Swap modes run the image from the code partition, which is where its
 * trailer lives (the same slot boot_is_img_confirmed() looks at).
 */
#define RUNNING_SLOT_ID DT_PARTITION_ID(DT_CHOSEN(zephyr_code_partition))

/** Cached enum sm_image_status. */
static atomic_t cached = ATOMIC_INIT(SM_IMAGE_UNKNOWN);

/** Non-zero while an image management write is in progress. */
static atomic_t held;

/** Serialises the IDLE to ARMED transition against sm_image_hold(). */
static K_MUTEX_DEFINE(gate_lock);

/** Last refusal reason reported, so it is logged once and not every update. */
static enum sm_image_status reported = SM_IMAGE_CONFIRMED;

/* sm_image_status_str - see image.h */
const char *sm_image_status_str(enum sm_image_status status)
{
	switch (status) {
	case SM_IMAGE_CONFIRMED:	return "confirmed";
	case SM_IMAGE_UNCONFIRMED:	return "unconfirmed";
	case SM_IMAGE_PENDING:		return "pending";
	case SM_IMAGE_UNKNOWN:		return "unknown";
	default:			return "unknown";
	}
}

/** @brief Read the status from the boot trailers. */
static enum sm_image_status read_status(void)
{
	const struct flash_area *fa;
	struct boot_swap_state st;
	int rc;

	/* boot_is_img_confirmed() reports a read error as "not confirmed".
	 * Read the trailer once more to tell the two apart: an unreadable
	 * status is reported as such, but refuses arming all the same.
	 */
	rc = flash_area_open(RUNNING_SLOT_ID, &fa);
	if (rc != 0) {
		LOG_ERR("image status: cannot open the running slot (%d)", rc);
		return SM_IMAGE_UNKNOWN;
	}

	rc = boot_read_swap_state(fa, &st);
	flash_area_close(fa);
	if (rc != 0) {
		LOG_ERR("image status: cannot read the boot trailer (%d)", rc);
		return SM_IMAGE_UNKNOWN;
	}

	if (!boot_is_img_confirmed()) {
		return SM_IMAGE_UNCONFIRMED;
	}

	rc = mcuboot_swap_type();
	switch (rc) {
	case BOOT_SWAP_TYPE_NONE:
		return SM_IMAGE_CONFIRMED;
	case BOOT_SWAP_TYPE_TEST:
	case BOOT_SWAP_TYPE_PERM:
	case BOOT_SWAP_TYPE_REVERT:
		return SM_IMAGE_PENDING;
	default:
		/* BOOT_SWAP_TYPE_FAIL, _PANIC or a negative errno. */
		LOG_ERR("image status: unexpected swap type %d", rc);
		return SM_IMAGE_UNKNOWN;
	}
}

/* sm_image_status - see image.h */
enum sm_image_status sm_image_status(void)
{
	return (enum sm_image_status)atomic_get(&cached);
}

/* sm_image_refresh - see image.h */
enum sm_image_status sm_image_refresh(void)
{
	enum sm_image_status status = read_status();
	enum sm_image_status old = (enum sm_image_status)atomic_set(&cached, status);

	if (status != old) {
		LOG_INF("image status: %s", sm_image_status_str(status));
	}

	return status;
}

/* sm_image_hold - see image.h */
void sm_image_hold(void)
{
	(void)k_mutex_lock(&gate_lock, K_FOREVER);
	atomic_set(&held, 1);
	(void)k_mutex_unlock(&gate_lock);
}

/* sm_image_release - see image.h */
void sm_image_release(void)
{
	/* Refresh before letting go, so the machine never sees the stale
	 * status of before the command.
	 */
	(void)sm_image_refresh();
	atomic_set(&held, 0);
}

/* sm_image_init - see state_internal.h */
void sm_image_init(void)
{
	reported = SM_IMAGE_CONFIRMED;
	(void)sm_image_refresh();
}

/* sm_image_arm_permitted - see state_internal.h */
bool sm_image_arm_permitted(void)
{
	enum sm_image_status status = sm_image_status();

	if (status == SM_IMAGE_CONFIRMED) {
		reported = SM_IMAGE_CONFIRMED;
		/* A hold is transient (one SMP request), not worth a log line. */
		return atomic_get(&held) == 0;
	}

	if (status != reported) {
		LOG_WRN("arming refused: firmware image %s",
			sm_image_status_str(status));
		sm_event(SM_EV_ARM_REFUSED_IMAGE);
		reported = status;
	}

	return false;
}

/* sm_image_transition - see state_internal.h */
bool sm_image_transition(enum sm_state to)
{
	bool permitted;

	/* Re-checked under the lock: a hold taken between the caller's
	 * sm_image_arm_permitted() and here must still win.
	 */
	(void)k_mutex_lock(&gate_lock, K_FOREVER);
	permitted = atomic_get(&held) == 0 && sm_image_status() == SM_IMAGE_CONFIRMED;
	if (permitted) {
		sm_transition(to);
	}
	(void)k_mutex_unlock(&gate_lock);

	return permitted;
}
