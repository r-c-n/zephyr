# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rpi_ota)

target_sources(app PRIVATE src/main.c)

zephyr_include_directories(${APPLICATION_SOURCE_DIR}/src/configs)

set(hal_rpi_pico_common ${ZEPHYR_HAL_RPI_PICO_MODULE_DIR}/src/common)
set(hal_rpi_pico_rp2_common ${ZEPHYR_HAL_RPI_PICO_MODULE_DIR}/src/rp2_common)
include(${ZEPHYR_HAL_RPI_PICO_MODULE_DIR}/pico_sdk_version.cmake)
zephyr_include_directories(
  ${hal_rpi_pico_common}/pico_rpi_connect
  ${hal_rpi_pico_common}/pico_rpi_connect/include
  ${hal_rpi_pico_common}/pico_rpi_connect_ota/include
  ${hal_rpi_pico_common}/boot_uf2_headers/include
  ${hal_rpi_pico_rp2_common}/pico_ffs/include
  ${hal_rpi_pico_rp2_common}/pico_flash_image/include
)
zephyr_library_sources(
  ${hal_rpi_pico_common}/pico_rpi_connect/rpi_connect_zephyr.c
  ${hal_rpi_pico_common}/pico_rpi_connect_ota/rpi_connect_ota.c
  ${hal_rpi_pico_rp2_common}/pico_ffs/ffs.c
  ${hal_rpi_pico_rp2_common}/pico_ffs/ffs_internal.c
  ${hal_rpi_pico_rp2_common}/pico_flash/flash.c
  ${hal_rpi_pico_rp2_common}/pico_flash_image/flash_image.c
  ${hal_rpi_pico_rp2_common}/pico_unique_id/unique_id.c
)
zephyr_compile_definitions(
  PICO_ON_DEVICE
  PICO_SDK_VERSION_STRING="${PICO_SDK_VERSION_STRING}"
  RPI_CONNECT_ERROR_ENABLE=1
  RPI_CONNECT_INFO_ENABLE=1
  RPI_CONNECT_DEBUG_ENABLE=0
  RPI_CONNECT_OTA_ERROR_ENABLE=1
  RPI_CONNECT_OTA_INFO_ENABLE=1
  RPI_CONNECT_OTA_DEBUG_ENABLE=0
)

set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated/)
generate_inc_file_for_target(
  app
  src/rpi-connect-cert.der
  ${gen_dir}/rpi-connect-cert.der.inc
)
