#include "../stm32/Core/Src/uart.c"
#include <assert.h>

void receive_on_esp(uint8_t byte);
void receive_on_stm(uint8_t byte) { rx_feed(byte); }
int HAL_UART_Transmit_IT(UART_HandleTypeDef* h, uint8_t* buf, uint16_t n)
{
    (void)h;
    while (n--) receive_on_esp(*buf++);
    return HAL_OK;
}

void echo_config_and_emit(void)
{
    UART_Command cmd;
    assert(UART_read(&cmd));
    assert(cmd.type == UART_CMD_SET_CONFIG && cmd.config.version == 4 && cmd.config.protections == 9);
    assert(cmd.config.pumpTrip == 12 && cmd.config.lowDelay == 25);
    assert(cmd.config.vmin == 207 && cmd.config.vmax == 253 && cmd.config.vgain == 460);
    UART_HandleTypeDef uart = {1};
    UART_Init(&uart);
    UART_sendAck(cmd.seq, PROTO_CMD_SET_CONFIG, PROTO_ACK_OK);
    HAL_UART_TxCpltCallback(&uart);
    UART_sendConfig(&cmd.config, cmd.seq);
    HAL_UART_TxCpltCallback(&uart);
    ProtoTelemetry t = {.priority=LOCK_SET | (LOCK_PUMP << 1),.temperature_cc=-250, .flags=PROTO_FLAG_TEMP_VALID | PROTO_FLAG_PRESSURE_STATIC,
        .pump_current_ma=3100, .tick_ms=1234, .adc_rms_x10=5000,
                        .mains_dv=2300, .mains_status=1};
    UART_sendTelemetry(&t, 0);
    HAL_UART_TxCpltCallback(&uart);
}

void check_lock_frame(void)
{
    UART_Command cmd;
    assert(UART_read(&cmd));
    assert(cmd.type == UART_CMD_SET_LOCK && cmd.lock == (LOCK_SET | LOCK_STATION));
}
