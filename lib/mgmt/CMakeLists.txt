# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources(flight_lock.c)
zephyr_library_sources_ifdef(CONFIG_AURORA_MGMT aurora_mgmt.c)
zephyr_library_sources_ifdef(CONFIG_AURORA_MGMT_SENSORS sensors.c)
zephyr_library_sources_ifdef(CONFIG_AURORA_MGMT_FILES files.c)
zephyr_library_sources_ifdef(CONFIG_MCUMGR_TRANSPORT_SHELL shell_channel.c)

if(CONFIG_AURORA_MGMT_IMAGE)
  zephyr_library_sources(image.c)
  zephyr_library_link_libraries(MCUBOOT_BOOTUTIL)

  # An image upload without a board ID would let any board's image in.
  foreach(part VID CID)
    # A raw UUID: 32 hex digits, dashes ignored (as lib/mgmt/image.c parses it).
    string(REPLACE "-" "" hex "${CONFIG_AURORA_MGMT_IMAGE_${part}}")
    string(LENGTH "${hex}" hex_len)
    if(NOT hex MATCHES "^[0-9a-fA-F]+$" OR NOT hex_len EQUAL 32)
      message(FATAL_ERROR
        "Image upload needs a board ID, but CONFIG_AURORA_MGMT_IMAGE_${part} is "
        "'${CONFIG_AURORA_MGMT_IMAGE_${part}}'. Set CONFIG_MCUBOOT_IMGTOOL_UUID_${part}_NAME "
        "to a raw UUID in the board's Kconfig.defconfig.")
    endif()
    if(CONFIG_MCUBOOT_IMGTOOL_UUID_${part} AND
       NOT "${CONFIG_AURORA_MGMT_IMAGE_${part}}" STREQUAL "${CONFIG_MCUBOOT_IMGTOOL_UUID_${part}_NAME}")
      message(FATAL_ERROR
        "CONFIG_AURORA_MGMT_IMAGE_${part} differs from CONFIG_MCUBOOT_IMGTOOL_UUID_${part}_NAME: "
        "the board would refuse its own images.")
    endif()
  endforeach()
endif()
