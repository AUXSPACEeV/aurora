/*
 * Copyright (c) 2025-2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef APP_LIB_STATE_AUDIT_H_
#define APP_LIB_STATE_AUDIT_H_

#include <stdint.h>
#include <aurora/lib/state/state.h>

/**
 * @defgroup lib_state_audit State Machine Audit Log
 * @ingroup lib_state
 * @{
 *
 * @brief Ring-buffer based audit log for state machine transitions and events.
 *
 * Records timestamped entries for state transitions and notable events.
 * The log is a fixed-size ring buffer; oldest entries are silently
 * overwritten when the buffer is full.
 *
 * With the data logger built in, every entry also goes into the flight log
 * (@ref data_logger_sm_audit), next to the measurements; that is where it
 * is kept.  The ring is for the shell.
 */

/**
 * @brief Every event the state machine records, with its text.
 *
 * The id is what the flight log stores (see @ref dl_sm_audit), so this list
 * is append-only: never reorder, renumber or reuse an entry, or older logs
 * read back with the wrong text.  tools/binlog.py reads the texts from here.
 */
#define SM_EVENT_LIST(X)                                                       \
	X(SM_EV_INITIALIZED,         "state machine initialized")             \
	X(SM_EV_RESET,               "state machine reset")                   \
	X(SM_EV_THRESHOLDS_CHANGED,  "thresholds changed")                    \
	X(SM_EV_ERROR_MITIGATED,     "error mitigated, returning to IDLE")    \
	X(SM_EV_RBF_REMOVED,         "RBF removed")                           \
	X(SM_EV_RBF_INSTALLED,       "RBF installed")                         \
	X(SM_EV_WDT_RECOVERED,       "recovered after watchdog reset")        \
	X(SM_EV_WDT_REFUSED_SAFE,    "recovery refused: interlock safe")      \
	X(SM_EV_WDT_REFUSED_OFF_PAD, "recovery refused: not on the pad")      \
	X(SM_EV_ARM_DEFERRED_BUSY,   "arm deferred: flight log busy")         \
	X(SM_EV_ARM_REFUSED_OFFLINE, "arm refused: flight log offline")       \
	X(SM_EV_ARM_CALIBRATED,      "attitude calibration complete, arming") \
	X(SM_EV_ARM_ABORTED_OFFLINE, "arm aborted: flight log offline")       \
	X(SM_EV_ORIENTATION_LOST,    "orientation below threshold")           \
	X(SM_EV_BOOST_TIMED,                                                   \
	  "orientation, altitude and timing threshold reached")               \
	X(SM_EV_BOOST_CONDITIONS,    "orientation and altitude threshold reached") \
	X(SM_EV_APOGEE_TIMEOUT,      "apogee timeout expired")                \
	X(SM_EV_REDUNDANT_TIMEOUT,   "redundant timeout expired")           \
	X(SM_EV_ARM_REFUSED_IMAGE,   "arm refused: firmware update not finished") \
	X(SM_EV_WDT_REFUSED_IMAGE,   "recovery refused: firmware update not finished")

/** @cond INTERNAL_HIDDEN */
#define SM_EVENT_ENUM(id, text) id,
/** @endcond */

/** @brief State machine event, see @ref SM_EVENT_LIST. */
enum sm_event_id {
	SM_EVENT_LIST(SM_EVENT_ENUM)
	SM_EV_COUNT, /**< Number of events, not an event. */
};

/**
 * @brief Text of an event.
 *
 * @return The text, or "unknown event" for an id out of range.
 */
const char *sm_event_str(enum sm_event_id event);

/** @brief Type of audit log entry. */
enum sm_audit_type {
	SM_AUDIT_TRANSITION,	/**< State transition. */
	SM_AUDIT_EVENT,		/**< Notable event (timeout, error, etc.). */
};

/** @brief Single audit log entry. */
struct sm_audit_entry {
	uint64_t timestamp_ns;		/**< Uptime in nanoseconds when recorded. */
	enum sm_audit_type type;	/**< Entry type. */
	enum sm_state from;		/**< Previous state (transitions only). */
	enum sm_state to;		/**< New state (transitions only). */
	enum sm_event_id event;		/**< Event (events only). */
};

/**
 * @brief Record a state transition in the audit log.
 *
 * @param from Previous state.
 * @param to   New state.
 */
void sm_audit_transition(enum sm_state from, enum sm_state to);

/**
 * @brief Record a notable event in the audit log.
 *
 * @param state Current state when the event occurred.
 * @param event The event.
 */
void sm_audit_event(enum sm_state state, enum sm_event_id event);

/**
 * @brief Get the number of entries currently stored in the audit log.
 *
 * @return Number of entries (up to CONFIG_AURORA_STATE_MACHINE_AUDIT_LOG_SIZE).
 */
uint32_t sm_audit_count(void);

/**
 * @brief Read an entry from the audit log.
 *
 * Index 0 is the oldest entry still in the buffer.
 *
 * @param idx   Index of the entry to read (0 = oldest).
 * @param entry Output pointer filled on success.
 *
 * @retval 0      Success.
 * @retval -EINVAL idx out of range or entry is NULL.
 */
int sm_audit_get(uint32_t idx, struct sm_audit_entry *entry);

/**
 * @brief Clear all entries from the audit log.
 */
void sm_audit_clear(void);

/** @} */

#endif /* APP_LIB_STATE_AUDIT_H_ */
