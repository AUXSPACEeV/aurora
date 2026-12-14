/**
 * @file data.h
 * @brief Flight-time logging glue for the sensor board state machine.
 *
 * Copyright (c) 2025-2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DATA_H
#define DATA_H

#include <stdbool.h>

#include <zephyr/devicetree.h>

#include <aurora/lib/baro.h>
#include <aurora/lib/state/state.h>

#if defined(CONFIG_IMU)
#include <aurora/lib/attitude.h>

/**
 * @brief The IMU attitude tracker, for recording its calibration.
 *
 * Owned by main.c; read-only for everyone else.
 */
const struct attitude *sensor_attitude(void);
#endif /* CONFIG_IMU */

#if defined(CONFIG_DATA_LOGGER_BIN)
void log_handle_flight_lifecycle(const enum sm_state prev_state, const enum sm_state state);
void log_flight_telemetry(void);

/**
 * @brief Open the flight log again after a watchdog reset on the pad.
 *
 * The recovery path writes the state machine's state directly rather than
 * transitioning into it, so the state machine task never sees the
 * IDLE->ARMED edge that @ref log_handle_flight_lifecycle keys the recorder
 * off.  Without this, a restored vehicle is armed but its flight is not
 * recorded.
 *
 * The binary FS backend appends to the file that was open before the reset,
 * so both parts read back as one stream with a gap.
 *
 * @param state State that was restored.  Only @c SM_ARMED opens the log.
 */
void log_resume_flight_after_reset(const enum sm_state state);
#else
static inline void log_handle_flight_lifecycle(const enum sm_state prev_state, const enum sm_state state) {}
static inline void log_flight_telemetry(void) {}
static inline void log_resume_flight_after_reset(const enum sm_state state) {}
#endif /* CONFIG_DATA_LOGGER_BIN */

/**
 * @brief Sample the battery voltage (at most every 500 ms), publish it on
 *        vbat_data_chan and log it.
 */
#if defined(CONFIG_VBAT) && DT_HAS_CHOSEN(auxspace_vbat)
void update_vbat(void);
#else
static inline void update_vbat(void) {}
#endif /* CONFIG_VBAT && DT_HAS_CHOSEN(auxspace_vbat) */

#if defined(CONFIG_AURORA_PAD_LINK)
void update_pad_link_data(void);
#else
static inline void update_pad_link_data(void) {}
#endif /*CONFIG_AURORA_PAD_LINK*/

/**
 * @brief Arming precondition: is flight-time data logging available?
 *
 * Feeds @ref sm_inputs.log_ready so the state machine refuses to leave IDLE
 * for ARMED and drops back from ARMED to IDLE pre-boost when the flight
 * cannot be recorded.  False when the boot-time disk bring-up found the raw
 * flight-log region unusable (with CONFIG_DATA_LOGGER_DISK_AUTO_MKFS), or
 * once opening the flight log at ARM time has failed (latched until
 * reboot).  Builds without the binary logger have nothing to gate on and
 * always report ready.
 */
#if defined(CONFIG_DATA_LOGGER_BIN)
bool log_flight_log_online(void);
#else
static inline bool log_flight_log_online(void) { return true; }
#endif /* CONFIG_DATA_LOGGER_BIN */

/**
 * @brief Arming precondition: is the flight log busy with the last flight?
 *
 * Feeds @ref sm_inputs.log_busy so the state machine holds IDLE (rather than
 * erroring) while the post-flight conversion still owns the recorder.
 */
#if defined(CONFIG_DATA_LOGGER_BIN)
bool log_flight_log_busy(void);
#else
static inline bool log_flight_log_busy(void) { return false; }
#endif /* CONFIG_DATA_LOGGER_BIN */

#endif /* DATA_H */
