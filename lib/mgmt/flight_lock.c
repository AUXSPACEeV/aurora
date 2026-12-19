/**
 * @file flight_lock.c
 * @brief Keep SMP writes away from an armed or flying vehicle.
 *
 * MCUmgr ships groups that can reset the board ("os reset"), replace the
 * firmware (img) or write files (fs).  Any of those reaching an armed or
 * flying vehicle - a bench cable left on the umbilical, a ground tool
 * replaying a queued command - would cost the flight or the recovery.
 *
 * Instead of hooking every group separately (and silently missing the next
 * one somebody enables), a single MGMT_EVT_OP_CMD_RECV hook sees every
 * request before its handler runs, and turns away every write while the
 * state machine is not on the ground and safe.  Reads pass, as they are
 * what a ground station needs to watch the vehicle, except reads of the SD
 * card: those compete with the flight logger for the card, and a stalled
 * write costs flight data.  Checking every request, not only the first of
 * a download, also stops a download that is running when the vehicle arms.
 *
 * Copyright (c) 2026 Auxspace e.V.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/logging/log.h>
/* os_mgmt.h uses BIT() without including it. */
#include <zephyr/sys/util.h>
#include <zephyr/mgmt/mcumgr/grp/os_mgmt/os_mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/mgmt/handlers.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>

#include <aurora/lib/mgmt.h>
#include <aurora/lib/state/state.h>

#if defined(CONFIG_AURORA_MGMT_IMAGE)
#include <aurora/lib/state/image.h>
#include "aurora_mgmt_internal.h"
#endif /* CONFIG_AURORA_MGMT_IMAGE */

LOG_MODULE_REGISTER(aurora_mgmt, CONFIG_AURORA_MGMT_LOG_LEVEL);

/* aurora_mgmt_writable - see mgmt.h */
bool aurora_mgmt_writable(void)
{
	enum sm_state state = sm_get_state();

	if (state == SM_IDLE) {
		return true;
	}

	/* Landed, expressed through the backend-agnostic predicates: neither
	 * on the pad nor in flight leaves the terminal states, and of those
	 * only SM_ERROR may have been entered mid-flight.
	 */
	return !sm_on_pad() && !sm_inflight() && state != SM_ERROR;
}

/** @brief Requests that read the SD card, which the flight logger needs for itself. */
static bool reads_card(uint16_t group, uint8_t id)
{
#if defined(CONFIG_AURORA_MGMT_FILES)
	if (group == AURORA_MGMT_GROUP_ID && id == AURORA_MGMT_ID_FILES) {
		return true;
	}
#endif /* CONFIG_AURORA_MGMT_FILES */

	ARG_UNUSED(id);

	return group == MGMT_GROUP_ID_FS;
}

/** @brief Writes that are harmless in any state. */
static bool write_always_allowed(uint16_t group, uint8_t id)
{
	/* "os echo" is a write by protocol, but only a connectivity check. */
	return group == MGMT_GROUP_ID_OS && id == OS_MGMT_ID_ECHO;
}

static enum mgmt_cb_return flight_lock_cb(uint32_t event,
					  enum mgmt_cb_return prev_status,
					  int32_t *rc, uint16_t *group,
					  bool *abort_more, void *data,
					  size_t data_size)
{
	const struct mgmt_evt_op_cmd_arg *cmd = data;

	ARG_UNUSED(group); /* used with CONFIG_AURORA_MGMT_IMAGE */
	ARG_UNUSED(abort_more);

	if (event != MGMT_EVT_OP_CMD_RECV || prev_status != MGMT_CB_OK ||
	    data_size != sizeof(*cmd)) {
		return MGMT_CB_OK;
	}

	bool locked = reads_card(cmd->group, cmd->id) ||
		      (cmd->op == MGMT_OP_WRITE && !write_always_allowed(cmd->group, cmd->id));

#if defined(CONFIG_AURORA_MGMT_IMAGE)
	/* Hold the state machine in IDLE before looking at its state: from
	 * here on it either has armed already, and the check below refuses,
	 * or it does not arm until the command is done (image.c ends the
	 * hold).  Otherwise it could arm between this check and the command
	 * marking an image for the next reset.
	 */
	if (cmd->group == MGMT_GROUP_ID_IMAGE && cmd->op == MGMT_OP_WRITE) {
		sm_image_hold();
	}
#endif /* CONFIG_AURORA_MGMT_IMAGE */

	if (!locked || aurora_mgmt_writable()) {
#if defined(CONFIG_AURORA_MGMT_IMAGE)
		if (!aurora_mgmt_image_check(cmd, rc, group)) {
			return MGMT_CB_ERROR_ERR;
		}
#endif /* CONFIG_AURORA_MGMT_IMAGE */
		return MGMT_CB_OK;
	}

	LOG_WRN("refused SMP request (group %u, id %u, op %u) in %s",
		cmd->group, cmd->id, cmd->op, sm_state_str(sm_get_state()));

	/* abort_more stays false: other hooks may still want to see the
	 * request, and the first error reported wins anyway.
	 */
	*rc = MGMT_ERR_EBADSTATE;

	return MGMT_CB_ERROR_RC;
}

static struct mgmt_callback flight_lock = {
	.callback = flight_lock_cb,
	.event_id = MGMT_EVT_OP_CMD_RECV,
};

static void flight_lock_register(void)
{
	mgmt_callback_register(&flight_lock);
}

MCUMGR_HANDLER_DEFINE(aurora_flight_lock, flight_lock_register);
