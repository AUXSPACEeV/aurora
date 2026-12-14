/*
 * Copyright (c) 2026 Auxspace e.V.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AURORA_LIB_MGMT_INTERNAL_H_
#define AURORA_LIB_MGMT_INTERNAL_H_

#include <zephyr/mgmt/mcumgr/smp/smp.h>

/** @brief sensors (read): latest sample of every source (sensors.c). */
int aurora_mgmt_sensors_read(struct smp_streamer *ctxt);

/** @brief files (read): log directories and their contents (files.c). */
int aurora_mgmt_files_read(struct smp_streamer *ctxt);

#endif /* AURORA_LIB_MGMT_INTERNAL_H_ */
