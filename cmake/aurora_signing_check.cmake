# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#
# Sysbuild helper: warn when MCUboot images are signed with the sample key of
# the MCUboot repository. Include it from the sysbuild.cmake of an application.
#
# The sample key is public. Anyone can sign firmware that a bootloader with
# this key accepts. Pass your own key with
#   -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=\"/path/to/key.pem\"
# See "Image signing" in the getting started guide.

if(SB_CONFIG_BOOTLOADER_MCUBOOT AND NOT SB_CONFIG_BOOT_SIGNATURE_TYPE_NONE)
  # Compare real paths, so that a copy in another folder is not flagged, but a
  # symlink or a relative path to the sample keys is.
  set(_aurora_sample_key FALSE)
  foreach(_key IN LISTS SB_CONFIG_BOOT_SIGNATURE_KEY_FILE)
    get_filename_component(_key_dir "${_key}" DIRECTORY)
    get_filename_component(_key_dir "${_key_dir}" REALPATH)
    get_filename_component(_mcuboot_dir "${ZEPHYR_MCUBOOT_MODULE_DIR}" REALPATH)
    if(_key_dir STREQUAL _mcuboot_dir)
      set(_aurora_sample_key TRUE)
    endif()
  endforeach()

  if(NOT SB_CONFIG_BOOT_SIGNATURE_KEY_FILE OR _aurora_sample_key)
    message(WARNING
      "\n"
      "  MCUboot signing uses the public sample key of MCUboot\n"
      "  (${SB_CONFIG_BOOT_SIGNATURE_KEY_FILE}).\n"
      "  Do not use these images on flight hardware. Sign with your own key:\n"
      "    west build ... -- -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=\\\"/path/key.pem\\\"\n")
  endif()
endif()
