# Host tests of the VSCP bootloaders in ../
#
#   cmake -S bootloader/tests -B build-boot-tests
#   cmake --build build-boot-tests -j4
#   ctest --test-dir build-boot-tests --output-on-failure

cmake_minimum_required(VERSION 3.16)
project(vscp_bootloader_tests LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()

set(BOOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set(WARN -Wall -Wextra -Werror)
  # The packages' own sources are built with warnings, but not as errors
  set(WARN_PKG -Wall -Wextra)
endif()

add_library(boot_harness STATIC harness.c protocol_suite.c fake_tool.c)
target_include_directories(boot_harness PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(boot_harness PRIVATE ${WARN})

# boot_test(name SOURCES test.c PACKAGE pkg.c ... INCLUDES dir ...)
function(boot_test name)
  cmake_parse_arguments(T "" "" "SOURCES;PACKAGE;INCLUDES;DEFINES" ${ARGN})
  add_executable(${name} ${T_SOURCES} ${T_PACKAGE})
  target_link_libraries(${name} PRIVATE boot_harness)
  target_include_directories(${name} PRIVATE ${T_INCLUDES})
  target_compile_definitions(${name} PRIVATE ${T_DEFINES})
  set_source_files_properties(${T_SOURCES} PROPERTIES COMPILE_OPTIONS "${WARN}")
  set_source_files_properties(${T_PACKAGE} PROPERTIES COMPILE_OPTIONS "${WARN_PKG}")
  add_test(NAME ${name} COMMAND ${name})
endfunction()

boot_test(test_resident
  SOURCES test_resident.c
  PACKAGE ${BOOT}/vscp-boot-resident/vscp_boot_resident.c
  INCLUDES ${BOOT}/vscp-boot-resident)

set(GW ${BOOT}/vscp-bootloader-gateways)
boot_test(test_gateways
  SOURCES test_gateways.c
  PACKAGE ${GW}/vscp_gateway_boot.c ${GW}/tool_backends.c ${GW}/msp430_bsl.c
  INCLUDES ${GW})

set(NRF ${BOOT}/vscp-nordic-nrf52-bridge)
boot_test(test_nordic
  SOURCES test_nordic.c
  PACKAGE ${NRF}/vscp_nordic_boot.c ${NRF}/nrfutil_posix.c
  INCLUDES ${NRF})

set(PICO ${BOOT}/vscp-raspberry-pi-pico-bridge)
boot_test(test_pico
  SOURCES test_pico.c
  PACKAGE ${PICO}/vscp_pico_boot.c ${PICO}/picotool_posix.c
  INCLUDES ${PICO})

set(ROM ${BOOT}/vscp-stm32-rom-bridge)
boot_test(test_stm32_rom
  SOURCES test_stm32_rom.c
  PACKAGE ${ROM}/vscp_stm32_boot.c ${ROM}/stm32_rom.c ${ROM}/profiles.c
  INCLUDES ${ROM})

set(KL ${BOOT}/vscp-nxp-kinetis-bridge)
boot_test(test_kinetis
  SOURCES test_kinetis.c
  PACKAGE ${KL}/vscp_kinetis_boot.c ${KL}/kinetis_uart.c
  INCLUDES ${KL})

set(GECKO ${BOOT}/vscp-silabs-gecko-bridge)
boot_test(test_gecko
  SOURCES test_gecko.c
  PACKAGE ${GECKO}/vscp_gecko_boot.c ${GECKO}/gecko_xmodem.c
  INCLUDES ${GECKO})

# STM32F103 resident loaders on a fake HAL. The flash is mapped at its real
# address, so these need Linux (MAP_FIXED_NOREPLACE) and a non-PIE-conflicting
# layout; they report "skipped" (exit 77) when the address is taken.
add_library(fake_stm32_hal STATIC fakes/fake_stm32_hal.c)
target_include_directories(fake_stm32_hal PUBLIC fakes)
target_compile_options(fake_stm32_hal PRIVATE ${WARN})

set(F103C ${BOOT}/vscp-stm32f103-boot-c)
boot_test(test_stm32f103_c
  SOURCES test_stm32f103.c
  PACKAGE ${F103C}/vscp_stm32_boot.c ${F103C}/stm32f103_flash.c
  INCLUDES ${F103C}
  DEFINES VSCP_STM32_HOST_TEST)
target_link_libraries(test_stm32f103_c PRIVATE fake_stm32_hal)
set_tests_properties(test_stm32f103_c PROPERTIES SKIP_RETURN_CODE 77)

set(F103CPP ${BOOT}/vscp-stm32f103-boot)
boot_test(test_stm32f103_cpp
  SOURCES test_stm32f103_cpp.cpp
  PACKAGE ${F103CPP}/vscp_stm32_boot.cpp ${F103CPP}/stm32f103_flash.cpp
  INCLUDES ${F103CPP} ${CMAKE_CURRENT_SOURCE_DIR}
  DEFINES VSCP_STM32_HOST_TEST)
target_link_libraries(test_stm32f103_cpp PRIVATE fake_stm32_hal)
set_tests_properties(test_stm32f103_cpp PROPERTIES SKIP_RETURN_CODE 77)

add_library(fake_esp_ota STATIC fakes/fake_esp_ota.c)
target_include_directories(fake_esp_ota PUBLIC fakes)
target_compile_options(fake_esp_ota PRIVATE ${WARN})

boot_test(test_esp32
  SOURCES test_esp32.cpp
  PACKAGE ${BOOT}/vscp-esp32-ota/vscp_esp32_ota.cpp
  INCLUDES ${BOOT}/vscp-esp32-ota)
target_link_libraries(test_esp32 PRIVATE fake_esp_ota)
