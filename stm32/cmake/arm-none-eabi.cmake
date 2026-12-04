# Toolchain file for the STM32F042K6 project.
# It uses the GNU Tools for STM32 bundled with STM32CubeIDE, so the
# existing CubeIDE installation remains the source of the compiler.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT DEFINED ARM_TOOLCHAIN_PATH)
    file(GLOB _gcc_candidates
        "C:/ST/STM32CubeIDE_*/STM32CubeIDE/plugins/com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.*/tools/bin/arm-none-eabi-gcc.exe"
    )
    if(_gcc_candidates)
        list(SORT _gcc_candidates)
        list(GET _gcc_candidates -1 _gcc)
        get_filename_component(ARM_TOOLCHAIN_PATH "${_gcc}" DIRECTORY)
        set(ARM_TOOLCHAIN_PATH "${ARM_TOOLCHAIN_PATH}" CACHE PATH "GNU Tools for STM32 bin directory" FORCE)
    endif()
endif()

if(NOT ARM_TOOLCHAIN_PATH)
    message(FATAL_ERROR
        "arm-none-eabi-gcc was not found. Install STM32CubeIDE or set "
        "ARM_TOOLCHAIN_PATH to the folder containing arm-none-eabi-gcc.exe.")
endif()

set(CMAKE_C_COMPILER   "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-gcc.exe")
set(CMAKE_ASM_COMPILER "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-gcc.exe")
set(CMAKE_CXX_COMPILER "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-g++.exe")
set(CMAKE_AR           "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-ar.exe")
set(CMAKE_OBJCOPY      "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-objcopy.exe")
set(CMAKE_OBJDUMP      "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-objdump.exe")
set(CMAKE_SIZE         "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-size.exe")
set(CMAKE_GDB          "${ARM_TOOLCHAIN_PATH}/arm-none-eabi-gdb.exe")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Keep CMake from looking for host libraries/tools.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
