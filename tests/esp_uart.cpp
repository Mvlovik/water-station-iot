#include "../esp8266/src/uart.cpp"
#include <cassert>
#include <cstdio>

uint32_t clock_ms = 10;
extern "C" void receive_on_esp(uint8_t byte) { feed(byte); }
extern "C" void echo_config_and_emit();
extern "C" void check_lock_frame();
void Telemetry_OnFrame(const ProtoTelemetry&) {}
void Telemetry_OnEvent(const ProtoEvent&) {}
void Telemetry_OnSensorEvent(const ProtoSensorEvent&) {}

int main() {
    UART_Init();
    ProtoConfig cfg{};
    cfg.version = 4; cfg.protections = 9;
    cfg.pumpTrip = 12; cfg.waterTrip = 16; cfg.lowDelay = 25; cfg.highDelay = 30;
    cfg.vmin = 207;
    cfg.vmax = 253;
    cfg.vgain = 460;
    UART_SetConfig(cfg);
    echo_config_and_emit();
    assert(g_config_valid && g_config_dirty && g_stm32_online);
    assert(g_stm32_config.vgain == 460 && g_stm32_config.vmax == 253);
    assert(g_stm32_config.protections == 9);
    assert(g_stm32_config.waterTrip == 16 && g_stm32_config.highDelay == 30);
    assert(g_telemetry.temperature_cc == -250);
    assert(g_telemetry.flags == (PROTO_FLAG_TEMP_VALID | PROTO_FLAG_PRESSURE_STATIC));
    assert(g_telemetry.mains_dv == 2300 && g_telemetry.mains_status == 1);
    assert(g_telemetry.adc_rms_x10 == 5000 && g_telemetry.pump_current_ma == 3100);
    assert(g_telemetry.priority == (LOCK_SET | (LOCK_PUMP << 1)));
    UART_SetLock(LOCK_SET | LOCK_STATION);
    check_lock_frame();
    clock_ms = 4000;
    UART_Loop();
    assert(!g_stm32_online && !g_config_valid);
    puts("ESP -> STM32 -> ESP: config, telemetry and timeout OK");
}
