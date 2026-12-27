#ifndef UART_H
#define UART_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f0xx_hal.h"
#include <stdint.h>
#include <stdbool.h>
#include "protocol.h"

typedef enum {
    UART_CMD_NONE = 0,
    UART_CMD_GET_CONFIG,
    UART_CMD_SET_CONFIG,
    UART_CMD_SET_PUMP_MODE,
    UART_CMD_SET_WATERING,
    UART_CMD_SET_PRIORITY,
    UART_CMD_CLEAR_FAULTS,
    UART_CMD_SET_LOCK,
    UART_CMD_GET_STATE
} UART_CmdType;

typedef struct {
    UART_CmdType type;
    uint8_t      seq;
    ProtoConfig  config;
    uint8_t      pump_mode;
    uint8_t      watering_on;
    uint8_t      priority;
    uint8_t      lock;
    uint8_t      clear_mask;
} UART_Command;

void UART_Init(UART_HandleTypeDef *huart);

/* Call once per main-loop iteration. Handles TX timeout/queue restart. */
void UART_Poll(void);

bool UART_isAvailable(void);
bool UART_read(UART_Command *out);

void UART_sendTelemetry(const ProtoTelemetry *telemetry, uint8_t seq);
void UART_sendConfig(const ProtoConfig *config, uint8_t seq);
void UART_sendAck(uint8_t seq, uint8_t acked_cmd, uint8_t status);
void UART_sendEventPump(uint8_t pump_id, bool commanded_state,
                        bool actual_state, uint32_t duration_sec);
void UART_sendSensorEvent(const ProtoSensorEvent *event);

#ifdef __cplusplus
}
#endif

#endif /* UART_H */
