# CMake toolchain file for the Arm GNU Toolchain (bare-metal Cortex-M0).
#
# The toolchain is found from ARM_GCC_ROOT (CMake -D or environment variable)
# if set, otherwise from arm-none-eabi-gcc on PATH. For machine-specific
# settings use a (git-ignored) CMakeUserPresets.json.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT ARM_GCC_ROOT AND DEFINED ENV{ARM_GCC_ROOT})
  set(ARM_GCC_ROOT "$ENV{ARM_GCC_ROOT}")
endif()

if(ARM_GCC_ROOT)
  set(_BIN "${ARM_GCC_ROOT}/bin/")
else()
  find_program(_ARM_GCC arm-none-eabi-gcc)
  if(NOT _ARM_GCC)
    message(FATAL_ERROR "arm-none-eabi-gcc not found: add it to PATH or set ARM_GCC_ROOT")
  endif()
  get_filename_component(_BIN "${_ARM_GCC}" DIRECTORY)
  set(_BIN "${_BIN}/")
endif()

if(CMAKE_HOST_WIN32)
  set(_EXE ".exe")
else()
  set(_EXE "")
endif()

set(CMAKE_C_COMPILER   "${_BIN}arm-none-eabi-gcc${_EXE}")
set(CMAKE_ASM_COMPILER "${_BIN}arm-none-eabi-gcc${_EXE}")
set(CMAKE_OBJCOPY      "${_BIN}arm-none-eabi-objcopy${_EXE}" CACHE FILEPATH "")
set(CMAKE_SIZE         "${_BIN}arm-none-eabi-size${_EXE}" CACHE FILEPATH "")

# Don't try to link a host executable during compiler checks.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
