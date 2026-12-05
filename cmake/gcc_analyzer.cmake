# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#
# GCC static analyzer (-fanalyzer) for aurora code only.
#
# Zephyr's ZEPHYR_SCA_VARIANT=gcc enables -fanalyzer for the whole build,
# including Zephyr, the HALs and MCUboot. That is slow, reports mostly
# third-party code, and GCC 14.3 crashes (internal compiler error) on some
# Zephyr files such as drivers/can/can_sja1000.c and bluetooth hci_core.c.
# This enables it only for the aurora libraries, drivers and applications.
#
# Enable with -DAURORA_GCC_ANALYZER=1 (also works at sysbuild level and as an
# environment variable). Each analyzed file writes <file>.c.sarif into the
# image's build directory; scripts/sca/gcc_analyzer_report.py collects them.
#
# Optional: AURORA_GCC_ANALYZER_OPTS, a list of extra compiler options.

zephyr_get(AURORA_GCC_ANALYZER)

if(NOT AURORA_GCC_ANALYZER)
  return()
endif()

if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU")
  message(FATAL_ERROR "AURORA_GCC_ANALYZER needs GCC, not ${CMAKE_C_COMPILER_ID}.")
endif()
if(CMAKE_C_COMPILER_VERSION VERSION_LESS 14.0)
  message(FATAL_ERROR "AURORA_GCC_ANALYZER needs GCC >= 14 for SARIF output, "
                      "found ${CMAKE_C_COMPILER_VERSION}.")
endif()

# ccache does not handle the extra SARIF output file
# (https://github.com/ccache/ccache/issues/1466).
zephyr_get(USE_CCACHE)
if(NOT "${USE_CCACHE}" STREQUAL "0")
  message(FATAL_ERROR "AURORA_GCC_ANALYZER needs ccache disabled: add -DUSE_CCACHE=0.")
endif()

zephyr_get(AURORA_GCC_ANALYZER_OPTS)

set(aurora_gcc_analyzer_flags
  -fanalyzer
  -fdiagnostics-format=sarif-file
  ${AURORA_GCC_ANALYZER_OPTS}
)
list(TRANSFORM aurora_gcc_analyzer_flags
     REPLACE "^(.+)$" "$<$<COMPILE_LANGUAGE:C>:\\1>")

message(STATUS "Aurora GCC analyzer: enabled for aurora sources")

# Directory scope: applies to every library created in drivers/ and lib/.
# This file must be included before those directories are added.
add_compile_options(${aurora_gcc_analyzer_flags})

# Aurora sources added with zephyr_library_sources() outside a zephyr_library()
# end up in Zephyr's own 'zephyr' library (drivers/pyro/pyro_shell.c does
# this). Tag those files individually once this directory is processed.
function(aurora_gcc_analyzer_tag_zephyr_sources)
  get_target_property(sources zephyr SOURCES)
  get_target_property(source_dir zephyr SOURCE_DIR)
  foreach(src IN LISTS sources)
    cmake_path(ABSOLUTE_PATH src BASE_DIRECTORY "${source_dir}" NORMALIZE)
    string(FIND "${src}" "${aurora_root}/lib/" in_lib)
    string(FIND "${src}" "${aurora_root}/drivers/" in_drivers)
    if((in_lib EQUAL 0 OR in_drivers EQUAL 0) AND src MATCHES "\\.c$")
      set_property(SOURCE "${src}" TARGET_DIRECTORY zephyr
                   APPEND PROPERTY COMPILE_OPTIONS ${aurora_gcc_analyzer_flags})
    endif()
  endforeach()
endfunction()

# The application sources (sensor_board/, abby/). The aurora module is also
# loaded into other images, such as MCUboot; leave their 'app' alone.
get_filename_component(aurora_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
cmake_path(IS_PREFIX aurora_root "${APPLICATION_SOURCE_DIR}" NORMALIZE app_is_aurora)
if(app_is_aurora AND TARGET app)
  target_compile_options(app PRIVATE ${aurora_gcc_analyzer_flags})
endif()

cmake_language(DEFER CALL aurora_gcc_analyzer_tag_zephyr_sources)
