cmake_minimum_required(VERSION 3.20)

if(NOT CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake")
endif()

project(lks32_wheel C ASM)

set(SDK "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lks32mc08x_gcc")
set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/ld/lks32mc088_32k.ld")

set(MCU_FLAGS -mcpu=cortex-m0 -mthumb -mfloat-abi=soft)

set(SDK_SOURCES
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_gpio.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_uart.c
  ${SDK}/lks32mc08x_periph_driver/Source/lks32mc08x_sys.c
)
# Vendor SDK code isn't warning-clean; silence it so ours stays readable.
set_source_files_properties(${SDK_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")

execute_process(
  COMMAND git -C "${CMAKE_CURRENT_SOURCE_DIR}" describe --always --dirty
  OUTPUT_VARIABLE GIT_DESC OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT GIT_DESC)
  string(TIMESTAMP GIT_DESC "%Y%m%d-%H%M")
endif()

# One image per board role (see src/board.h): lks32_wheel_master.{elf,bin} and
# lks32_wheel_slave.{elf,bin}.
function(add_wheel_image role is_slave)
  set(name lks32_wheel_${role})
  add_executable(${name}.elf
    src/startup.c
    src/board.c
    src/adc.c
    src/angle.c
    src/motor.c
    src/vesc.c
    src/main.c
    ${SDK_SOURCES}
  )
  target_include_directories(${name}.elf PRIVATE
    src
    ${SDK}/LKS32MC08x
    ${SDK}/lks32mc08x_periph_driver/Include
  )
  target_compile_definitions(${name}.elf PRIVATE
    FW_VERSION="${GIT_DESC}"
    BOARD_ROLE_SLAVE=${is_slave}
  )
  target_compile_options(${name}.elf PRIVATE
    ${MCU_FLAGS} -Os -g3 -std=gnu11
    -ffunction-sections -fdata-sections -fno-common
    -Wall -Wextra
  )
  target_link_options(${name}.elf PRIVATE
    ${MCU_FLAGS} -T${LINKER_SCRIPT} -nostartfiles -specs=nano.specs -specs=nosys.specs
    -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${name}.map -Wl,--print-memory-usage
  )
  set_target_properties(${name}.elf PROPERTIES LINK_DEPENDS ${LINKER_SCRIPT})
  add_custom_command(TARGET ${name}.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}.elf> ${CMAKE_CURRENT_BINARY_DIR}/${name}.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${name}.elf>
    COMMENT "objcopy -> ${name}.bin")
endfunction()

add_wheel_image(master 0)
add_wheel_image(slave 1)
