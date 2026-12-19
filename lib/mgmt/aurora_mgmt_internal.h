/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AURORA_LIB_MGMT_INTERNAL_H_
#define AURORA_LIB_MGMT_INTERNAL_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/smp/smp.h>

/** @brief sensors (read): latest sample of every source (sensors.c). */
int aurora_mgmt_sensors_read(struct smp_streamer *ctxt);

/** @brief files (read): log directories and their contents (files.c). */
int aurora_mgmt_files_read(struct smp_streamer *ctxt);

/**
 * @brief Board ID check for an image request that the flight lock let pass
 *        (image.c).
 *
 * Refuses an image state write while the image in the other slot carries
 * another board's ID or none.  Every other request passes.
 *
 * @param cmd   The request, as the MGMT_EVT_OP_CMD_RECV hook sees it.
 * @param rc    Set to an aurora_mgmt_err code when refused.
 * @param group Set to the aurora group ID when refused.
 * @retval true if the request may run.
 */
bool aurora_mgmt_image_check(const struct mgmt_evt_op_cmd_arg *cmd, int32_t *rc,
			     uint16_t *group);

#endif /* AURORA_LIB_MGMT_INTERNAL_H_ */
