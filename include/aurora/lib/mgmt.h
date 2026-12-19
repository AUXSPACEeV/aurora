/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AURORA_LIB_MGMT_H_
#define AURORA_LIB_MGMT_H_

#include <stdbool.h>

/**
 * @defgroup lib_mgmt MCUmgr management
 * @ingroup lib
 * @{
 *
 * @brief SMP (MCUmgr) access to the flight computer.
 *
 * Two parts:
 *
 * - The flight lock (always built when MCUmgr and the state machine are
 *   both enabled) refuses every SMP write - in any group, including the
 *   stock ones such as "os reset" - unless the vehicle is on the ground
 *   and safe, see @ref aurora_mgmt_writable.  Reads always pass.
 * - The "aurora" group (@c CONFIG_AURORA_MGMT) exposes the state machine
 *   status, the flight thresholds and a sensor snapshot.
 *
 * Commands of the aurora group (CBOR maps, SMP version 2; the full request
 * and response layout is in doc/lib/mgmt.md):
 *
 * - state (read): state name and ID, in_flight, writable, and with the
 *   firmware image arm gate built in, image: the boot status of the running
 *   firmware ("confirmed", "unconfirmed", "pending" or "unknown").
 * - thresholds (read): the running thresholds as values: {NAME: int}.
 * - thresholds (write): values, defaults, save; responds values, saved.
 * - threshold_info (read): name, unit, desc, min, max, default per field.
 * - sensors (read): uptime_ms and the latest imu, baro, flight and vbat
 *   samples, each with its age_ms; integers in thousandths of the unit.
 * - files (read): without dir, the log directories as dirs; with dir (and
 *   start), up to one response of its files as files: [{name, size}],
 *   plus next when more follow.  The files themselves are downloaded with
 *   MCUmgr's file group.
 *
 * A thresholds write is all-or-nothing: every name and range is checked
 * before anything is applied.  It starts from the running set, or from the
 * factory defaults with @c defaults = true, and is saved to flash unless
 * @c save = false.
 */

/** @brief SMP group ID of the aurora group. */
#define AURORA_MGMT_GROUP_ID CONFIG_AURORA_MGMT_GROUP_ID

/** @brief Command IDs of the aurora group. */
enum aurora_mgmt_id {
	AURORA_MGMT_ID_STATE = 0,          /**< State machine status. */
	AURORA_MGMT_ID_THRESHOLDS = 1,     /**< Read / write the thresholds. */
	AURORA_MGMT_ID_THRESHOLD_INFO = 2, /**< Names, units and limits. */
	AURORA_MGMT_ID_SENSORS = 3,        /**< Latest sample of every source. */
	AURORA_MGMT_ID_FILES = 4,          /**< List the log directories. */
};

/**
 * @brief Group-specific error codes (SMP version 2 "err.rc").
 *
 * Generic conditions use the stock MCUmgr codes instead, so any client can
 * show them: @c MGMT_ERR_EBADSTATE for a write the flight lock or the state
 * machine refused, @c MGMT_ERR_EINVAL for a malformed request.
 *
 * The error responses for @c FIELD_UNKNOWN and @c FIELD_RANGE carry the
 * offending name under the "field" key.
 */
enum aurora_mgmt_err {
	AURORA_MGMT_ERR_OK = 0,           /**< No error. */
	AURORA_MGMT_ERR_UNKNOWN,          /**< Unspecified error. */
	AURORA_MGMT_ERR_FIELD_UNKNOWN,    /**< No threshold with this name. */
	AURORA_MGMT_ERR_FIELD_RANGE,      /**< Value outside the field's limits. */
	AURORA_MGMT_ERR_STORE_FAILED,     /**< Applied, but saving to flash failed. */
	AURORA_MGMT_ERR_IMAGE_WRONG_BOARD, /**< Image state write: the image is for another board. */
	AURORA_MGMT_ERR_IMAGE_NO_BOARD_ID, /**< Image state write: the image has no board ID. */
};

/**
 * @brief Whether SMP writes are allowed right now.
 *
 * True on the ground and safe: in IDLE, and after touchdown (on neither the
 * pad nor in flight, and not in SM_ERROR, which may have been entered
 * mid-flight).  False while armed, in flight, or in error.
 *
 * @return True if the flight lock lets SMP writes through.
 */
bool aurora_mgmt_writable(void);

/**
 * @brief Whether SMP may read @p path.
 *
 * True for a file directly inside one of the exposed log directories
 * (CONFIG_AURORA_MGMT_FILES_*_DIR), false for anything else.
 *
 * @param path Absolute path, as given to fs_open().
 * @return True if the path may be read.
 */
bool aurora_mgmt_file_readable(const char *path);

/** @} */

#endif /* AURORA_LIB_MGMT_H_ */
