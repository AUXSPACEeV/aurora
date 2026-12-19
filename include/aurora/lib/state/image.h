/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef APP_LIB_STATE_IMAGE_H_
#define APP_LIB_STATE_IMAGE_H_

#include <stdbool.h>

/**
 * @defgroup lib_state_image Firmware image arm gate
 * @ingroup lib_state
 * @{
 *
 * @brief Refuse to arm while MCUboot could swap images on the next reset.
 *
 * After an update the new image runs on trial: any reset before it is
 * confirmed makes MCUboot swap back, and an image marked for test is swapped
 * in by the next reset.  A watchdog reset of an armed vehicle would then run
 * a swap on the pad or in flight, so the state machine only leaves IDLE for
 * ARMED while the running image is confirmed and no swap is pending.
 *
 * The status lives in flash, so it is read into a cache at sm_init() and
 * after every image management command (@ref sm_image_release), never by
 * the flight loop.
 *
 * Built with @c CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE.
 */

/** @brief MCUboot status of the running image, as far as arming cares. */
enum sm_image_status {
	SM_IMAGE_CONFIRMED = 0, /**< Confirmed, no swap pending: may arm. */
	SM_IMAGE_UNCONFIRMED,   /**< Running on trial: the next reset reverts it. */
	SM_IMAGE_PENDING,       /**< Another image is swapped in by the next reset. */
	SM_IMAGE_UNKNOWN,       /**< The boot status could not be read. */
};

/**
 * @brief Name of @p status as used in the SMP state response.
 *
 * @return "confirmed", "unconfirmed", "pending" or "unknown".
 */
const char *sm_image_status_str(enum sm_image_status status);

/**
 * @brief Cached status, as of the last refresh.
 *
 * Cheap: reads no flash.  Safe from any thread.
 */
enum sm_image_status sm_image_status(void);

/**
 * @brief Read the boot status from flash into the cache.
 *
 * @return The new status.
 */
enum sm_image_status sm_image_refresh(void);

/**
 * @brief Block arming for the duration of an image management write.
 *
 * Taken under the same lock as the IDLE to ARMED transition, so once this
 * returns, either the machine has already armed (and the caller sees that
 * through the state) or it will not arm until @ref sm_image_release.
 * The flight lock calls it before it checks the state.
 */
void sm_image_hold(void);

/**
 * @brief Refresh the status, then end a hold taken with @ref sm_image_hold.
 *
 * Harmless without a hold.
 */
void sm_image_release(void);

/** @} */

#endif /* APP_LIB_STATE_IMAGE_H_ */
