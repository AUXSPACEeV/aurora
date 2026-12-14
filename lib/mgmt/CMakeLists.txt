# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources(flight_lock.c)
zephyr_library_sources_ifdef(CONFIG_AURORA_MGMT aurora_mgmt.c)
zephyr_library_sources_ifdef(CONFIG_AURORA_MGMT_SENSORS sensors.c)
zephyr_library_sources_ifdef(CONFIG_AURORA_MGMT_FILES files.c)
zephyr_library_sources_ifdef(CONFIG_MCUMGR_TRANSPORT_SHELL shell_channel.c)
