cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake")
endif()

project(lks32_wheel C ASM)

set(SDK "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lks32mc08x_gcc")
set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/ld/lks32mc088_32k.ld")

set(MCU_FLAGS -mcpu=cortex-m0 -mthumb -mfloat-abi=soft)

add_executable(lks32_wheel.elf
  src/startup.c
  src/board.c
  src/adc.c
  src/angle.c
  src/motor.c
  src/main.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_gpio.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_uart.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_sys.c
)

target_include_directories(lks32_wheel.elf PRIVATE
  src
  ${SDK}/LKS32MC08x
  ${SDK}/lks32mc08x_periph_driver/Include
)

execute_process(
  COMMAND git -C "${CMAKE_CURRENT_SOURCE_DIR}" describe --always --dirty
  OUTPUT_VARIABLE GIT_DESC OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT GIT_DESC)
  string(TIMESTAMP GIT_DESC "%Y%m%d-%H%M")
endif()

target_compile_definitions(lks32_wheel.elf PRIVATE FW_VERSION="${GIT_DESC}")

target_compile_options(lks32_wheel.elf PRIVATE
  ${MCU_FLAGS} -Os -g3 -std=gnu11
  -ffunction-sections -fdata-sections -fno-common
  -Wall -Wextra
)
# Vendor SDK code isn't warning-clean; silence it so ours stays readable.
set_source_files_properties(
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_gpio.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_uart.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_sys.c
  PROPERTIES COMPILE_OPTIONS "-w")

target_link_options(lks32_wheel.elf PRIVATE
  ${MCU_FLAGS} -T${LINKER_SCRIPT} -nostartfiles -specs=nano.specs -specs=nosys.specs
  -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/lks32_wheel.map -Wl,--print-memory-usage
)
set_target_properties(lks32_wheel.elf PROPERTIES LINK_DEPENDS ${LINKER_SCRIPT})

add_custom_command(TARGET lks32_wheel.elf POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:lks32_wheel.elf> ${CMAKE_CURRENT_BINARY_DIR}/lks32_wheel.bin
  COMMAND ${CMAKE_SIZE} $<TARGET_FILE:lks32_wheel.elf>
  COMMENT "objcopy -> lks32_wheel.bin")
