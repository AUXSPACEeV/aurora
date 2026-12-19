# Copyright (c) 2025-2026, Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(aurora_lib_state_test)

# src/image.c injects boot trailer read errors through this wrapper.
zephyr_ld_options(-Wl,--wrap=boot_read_swap_state)

FILE(GLOB app_sources src/*.c)
target_sources(app PRIVATE ${app_sources})
target_link_libraries(app PRIVATE MCUBOOT_BOOTUTIL)
