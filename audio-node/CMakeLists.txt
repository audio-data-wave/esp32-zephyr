cmake_minimum_required(VERSION 3.28.0)

# hal_espressif and tf-psa-crypto are kept here because the shared Zephyr workspace does not
# include them. Both must match the revisions pinned in the workspace's zephyr/west.yml.
list(APPEND EXTRA_ZEPHYR_MODULES
  ${CMAKE_CURRENT_LIST_DIR}/modules/hal/espressif
  ${CMAKE_CURRENT_LIST_DIR}/modules/crypto/tf-psa-crypto
)

# Zephyr verifies the radio blobs by running "west blobs", which finds modules outside the
# workspace only through this environment variable.
set(ENV{EXTRA_ZEPHYR_MODULES} "${EXTRA_ZEPHYR_MODULES}")

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(audio_node)

target_sources(app PRIVATE
  src/main.c
  src/ble_prov.c
  src/wifi_link.c
)
