cmake_minimum_required(VERSION 3.21)

project(Water LANGUAGES C ASM)
option(WATER_STANDALONE "Local pressure control and buttons, no ESP8266" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# --- MCU / toolchain flags -------------------------------------------------
set(MCU_FLAGS -mcpu=cortex-m0 -mthumb -mfloat-abi=soft)

set(CMAKE_C_FLAGS_DEBUG   "-g3 -Os -DDEBUG")
set(CMAKE_C_FLAGS_RELEASE "-Os -DNDEBUG")
set(CMAKE_ASM_FLAGS_DEBUG   "-g3 -DDEBUG")
set(CMAKE_ASM_FLAGS_RELEASE "-g0")

add_compile_options(
    ${MCU_FLAGS}
    -ffunction-sections
    -fdata-sections
    -Wall
    --specs=nano.specs
)

# --- Sources ---------------------------------------------------------------
set(CORE_SOURCES
    Core/Src/button.c
    Core/Src/current_sensor.c
    Core/Src/error_store.c
    Core/Src/main.c
    Core/Src/relay_control.c
    Core/Src/settings.c
    Core/Src/speaker.c
    Core/Src/stm32f0xx_hal_msp.c
    Core/Src/stm32f0xx_it.c
    Core/Src/syscalls.c
    Core/Src/sysmem.c
    Core/Src/system_stm32f0xx.c
    $<$<NOT:$<BOOL:${WATER_STANDALONE}>>:Core/Src/uart.c>
    Core/Src/xdb401.c
)

set(HAL_SOURCES
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_adc.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_adc_ex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_cortex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_dma.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_exti.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_flash.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_flash_ex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_gpio.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_i2c.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_i2c_ex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_iwdg.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_pwr.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_pwr_ex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_rcc.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_rcc_ex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_tim.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_tim_ex.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_uart.c
    Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_uart_ex.c
)

set(STARTUP_SOURCE Core/Startup/startup_stm32f042k6tx.s)

add_executable(Water
    ${CORE_SOURCES}
    ${HAL_SOURCES}
    ${STARTUP_SOURCE}
)

# --- Include paths / defines ----------------------------------------------
target_include_directories(Water PRIVATE
    Core/Inc
    Drivers/STM32F0xx_HAL_Driver/Inc
    Drivers/STM32F0xx_HAL_Driver/Inc/Legacy
    Drivers/CMSIS/Device/ST/STM32F0xx/Include
    Drivers/CMSIS/Include
)

target_compile_definitions(Water PRIVATE
    $<$<BOOL:${WATER_STANDALONE}>:WATER_STANDALONE>
    USE_HAL_DRIVER
    STM32F042x6
)

# The CubeIDE startup file is a .s file assembled with the C preprocessor.
set_source_files_properties(${STARTUP_SOURCE} PROPERTIES
    LANGUAGE ASM
    COMPILE_OPTIONS "-x;assembler-with-cpp"
)

# --- Linker ----------------------------------------------------------------
set(LINKER_SCRIPT "${CMAKE_SOURCE_DIR}/STM32F042K6TX_FLASH.ld")

set_target_properties(Water PROPERTIES
    OUTPUT_NAME "Water"
    SUFFIX ".elf"
    LINK_DEPENDS "${LINKER_SCRIPT}"
)

target_link_options(Water PRIVATE
    ${MCU_FLAGS}
    -T${LINKER_SCRIPT}
    --specs=nosys.specs
    -Wl,--gc-sections
    -static
    --specs=nano.specs
    -Wl,-Map=${CMAKE_BINARY_DIR}/Water.map
    -Wl,--start-group
    -lc
    -lm
    -Wl,--end-group
)

# --- Post-build artifacts --------------------------------------------------
add_custom_command(TARGET Water POST_BUILD
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:Water>
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:Water> ${CMAKE_BINARY_DIR}/Water.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex   $<TARGET_FILE:Water> ${CMAKE_BINARY_DIR}/Water.hex
    COMMENT "Generating Water.bin / Water.hex"
)
