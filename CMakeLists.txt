# Copyright (c) 2021 Nordic Semiconductor ASA
# SPDX-License-Identifier: Apache-2.0
#
# This CMake file is picked by the Zephyr build system because it is defined
# as the module CMake entry point (see zephyr/module.yml).


# This is needed so that custom driver classes using system calls are taken into
# account
zephyr_syscall_include_directories(include)

zephyr_include_directories(include)

# Optional GCC static analyzer for aurora code (-DAURORA_GCC_ANALYZER=1)
include(cmake/gcc_analyzer.cmake)

add_subdirectory(drivers)
add_subdirectory(lib)
