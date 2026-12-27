#include "uart.h"
#include <string.h>

#define UART_TX_QUEUE_SIZE   8u
#define UART_RX_QUEUE_SIZE   4u
#define UART_TX_STUCK_MS     200u

/* ------------------------------------------------------------------------- */
/* CRC8 (MSB-first, poly 0x31)                                            */
/* ------------------------------------------------------------------------- */

static uint8_t crc8_update(uint8_t crc, uint8_t data)
{
    crc ^= data;
    for (uint8_t i = 0; i < 8; i++) {
        crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x31u)
                            : (uint8_t)(crc << 1);
    }
    return crc;
}

static uint8_t crc8_calc(uint8_t ver, uint8_t len, uint8_t seq,
                         uint8_t cmd, const uint8_t *payload)
{
    uint8_t crc = 0;
    crc = crc8_update(crc, ver);
    crc = crc8_update(crc, len);
    crc = crc8_update(crc, seq);
    crc = crc8_update(crc, cmd);
    for (uint8_t i = 0; i < len; i++) {
        crc = crc8_update(crc, payload[i]);
    }
    return crc;
}

/* ------------------------------------------------------------------------- */
/* TX queue                                                                  */
/* ------------------------------------------------------------------------- */

static UART_HandleTypeDef *s_huart = NULL;
static uint8_t s_rx_byte = 0;

static uint8_t  s_tx_buf[UART_TX_QUEUE_SIZE][PROTO_MAX_FRAME];
static uint8_t  s_tx_len[UART_TX_QUEUE_SIZE];
static uint8_t  s_tx_head = 0;
static uint8_t  s_tx_tail = 0;
static volatile uint8_t s_tx_count = 0;
static volatile bool     s_tx_busy = false;
static volatile uint32_t s_tx_start_tick = 0;

static void tx_start_next(void)
{
    if (s_tx_busy || s_tx_count == 0 || s_huart == NULL) {
        return;
    }

    s_tx_busy = true;
    s_tx_start_tick = HAL_GetTick();

    if (HAL_UART_Transmit_IT(s_huart, s_tx_buf[s_tx_tail], s_tx_len[s_tx_tail]) != HAL_OK) {
        s_tx_busy = false;
    }
}

static bool tx_enqueue(const uint8_t *frame, uint8_t len)
{
    if (len > PROTO_MAX_FRAME || s_tx_count >= UART_TX_QUEUE_SIZE) {
        return false;
    }

    memcpy(s_tx_buf[s_tx_head], frame, len);
    s_tx_len[s_tx_head] = len;
    s_tx_head = (uint8_t)((s_tx_head + 1u) % UART_TX_QUEUE_SIZE);
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    s_tx_count++;
    tx_start_next();
    __set_PRIMASK(mask);
    return true;
}

static void send_frame(uint8_t cmd, const uint8_t *payload, uint8_t len, uint8_t seq)
{
    if (len > PROTO_MAX_PAYLOAD) {
        return;
    }

    uint8_t frame[PROTO_MAX_FRAME];
    uint8_t idx = 0;

    frame[idx++] = PROTO_SOF;
    frame[idx++] = PROTO_VERSION;
    frame[idx++] = len;
    frame[idx++] = seq;
    frame[idx++] = cmd;

    if (len > 0 && payload != NULL) {
        memcpy(&frame[idx], payload, len);
        idx = (uint8_t)(idx + len);
    }

    frame[idx++] = crc8_calc(PROTO_VERSION, len, seq, cmd, payload);
    (void)tx_enqueue(frame, idx);
}

/* ------------------------------------------------------------------------- */
/* RX parser                                                                 */
/* ------------------------------------------------------------------------- */

typedef enum {
    RX_WAIT_SOF = 0,
    RX_WAIT_VER,
    RX_WAIT_LEN,
    RX_WAIT_SEQ,
    RX_WAIT_CMD,
    RX_WAIT_PAYLOAD,
    RX_WAIT_CRC
} RxState;

static RxState  s_rx_state = RX_WAIT_SOF;
static uint8_t  s_rx_ver;
static uint8_t  s_rx_len;
static uint8_t  s_rx_seq;
static uint8_t  s_rx_cmd;
static uint8_t  s_rx_idx;
static uint8_t  s_rx_payload[PROTO_MAX_PAYLOAD];

static UART_Command s_rx_queue[UART_RX_QUEUE_SIZE];
static uint8_t s_rx_head = 0;
static uint8_t s_rx_tail = 0;
static volatile uint8_t s_rx_count = 0;

static void rx_queue_push(const UART_Command *cmd)
{
    if (s_rx_count >= UART_RX_QUEUE_SIZE) {
        /* Main loop is not keeping up. Drop the oldest command. */
        s_rx_tail = (uint8_t)((s_rx_tail + 1u) % UART_RX_QUEUE_SIZE);
        s_rx_count--;
    }

    s_rx_queue[s_rx_head] = *cmd;
    s_rx_head = (uint8_t)((s_rx_head + 1u) % UART_RX_QUEUE_SIZE);
    s_rx_count++;
}

static void rx_dispatch(uint8_t cmd, uint8_t len, uint8_t seq)
{
    UART_Command out;
    memset(&out, 0, sizeof(out));
    out.seq = seq;

    switch (cmd) {
    case PROTO_CMD_GET_CONFIG:
        if (len != 0) return;
        out.type = UART_CMD_GET_CONFIG;
        break;

    case PROTO_CMD_SET_CONFIG:
        if (len != sizeof(ProtoConfig)) return;
        out.type = UART_CMD_SET_CONFIG;
        memcpy(&out.config, s_rx_payload, sizeof(ProtoConfig));
        break;

    case PROTO_CMD_SET_PUMP_MODE:
        if (len != 1) return;
        out.type = UART_CMD_SET_PUMP_MODE;
        out.pump_mode = s_rx_payload[0];
        break;

    case PROTO_CMD_SET_WATERING:
        if (len != 1) return;
        out.type = UART_CMD_SET_WATERING;
        out.watering_on = s_rx_payload[0];
        break;

    case PROTO_CMD_SET_LOCK:
        if (len != 1) return;
        out.type = UART_CMD_SET_LOCK;
        out.lock = s_rx_payload[0];
        break;

    case PROTO_CMD_SET_PRIORITY:
        if (len != 1) return;
        out.type = UART_CMD_SET_PRIORITY;
        out.priority = s_rx_payload[0];
        break;

    case PROTO_CMD_CLEAR_FAULTS:
        if (len != 1) return;
        out.type = UART_CMD_CLEAR_FAULTS;
        out.clear_mask = s_rx_payload[0];
        break;

    case PROTO_CMD_GET_STATE:
        if (len != 0) return;
        out.type = UART_CMD_GET_STATE;
        break;

    default:
        return;
    }

    rx_queue_push(&out);
}

static void rx_reset(void)
{
    s_rx_state = RX_WAIT_SOF;
    s_rx_ver = 0;
    s_rx_len = 0;
    s_rx_seq = 0;
    s_rx_cmd = 0;
    s_rx_idx = 0;
}

static void rx_feed(uint8_t byte)
{
    switch (s_rx_state) {
    case RX_WAIT_SOF:
        if (byte == PROTO_SOF) s_rx_state = RX_WAIT_VER;
        break;

    case RX_WAIT_VER:
        if (byte != PROTO_VERSION) { rx_reset(); break; }
        s_rx_ver = byte;
        s_rx_state = RX_WAIT_LEN;
        break;

    case RX_WAIT_LEN:
        if (byte > PROTO_MAX_PAYLOAD) { rx_reset(); break; }
        s_rx_len = byte;
        s_rx_state = RX_WAIT_SEQ;
        break;

    case RX_WAIT_SEQ:
        s_rx_seq = byte;
        s_rx_state = RX_WAIT_CMD;
        break;

    case RX_WAIT_CMD:
        s_rx_cmd = byte;
        s_rx_idx = 0;
        s_rx_state = (s_rx_len == 0) ? RX_WAIT_CRC : RX_WAIT_PAYLOAD;
        break;

    case RX_WAIT_PAYLOAD:
        s_rx_payload[s_rx_idx++] = byte;
        if (s_rx_idx >= s_rx_len) s_rx_state = RX_WAIT_CRC;
        break;

    case RX_WAIT_CRC:
        if (crc8_calc(s_rx_ver, s_rx_len, s_rx_seq, s_rx_cmd, s_rx_payload) == byte) {
            rx_dispatch(s_rx_cmd, s_rx_len, s_rx_seq);
        }
        rx_reset();
        break;

    default:
        rx_reset();
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* HAL callbacks                                                             */
/* ------------------------------------------------------------------------- */

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (s_huart != NULL && huart->Instance == s_huart->Instance) {
        rx_feed(s_rx_byte);
        HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
    }
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (s_huart != NULL && huart->Instance == s_huart->Instance) {
        s_tx_busy = false;
        if (s_tx_count > 0) {
            s_tx_tail = (uint8_t)((s_tx_tail + 1u) % UART_TX_QUEUE_SIZE);
            s_tx_count--;
        }
        tx_start_next();
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (s_huart != NULL && huart->Instance == s_huart->Instance) {
        rx_reset();
        s_tx_busy = false;
        __HAL_UART_CLEAR_PEFLAG(s_huart);
        __HAL_UART_CLEAR_FEFLAG(s_huart);
        __HAL_UART_CLEAR_NEFLAG(s_huart);
        __HAL_UART_CLEAR_OREFLAG(s_huart);
        HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void UART_Init(UART_HandleTypeDef *huart)
{
    s_huart = huart;
    rx_reset();
    s_tx_head = s_tx_tail = s_tx_count = 0;
    s_tx_busy = false;
    s_rx_head = s_rx_tail = s_rx_count = 0;

    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

void UART_Poll(void)
{
    if (s_tx_busy && (HAL_GetTick() - s_tx_start_tick) > UART_TX_STUCK_MS) {
        s_tx_busy = false;
    }

    if (!s_tx_busy) {
        tx_start_next();
    }
}

bool UART_isAvailable(void)
{
    return s_rx_count > 0;
}

bool UART_read(UART_Command *out)
{
    if (s_rx_count == 0) {
        return false;
    }

    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    *out = s_rx_queue[s_rx_tail];
    s_rx_tail = (uint8_t)((s_rx_tail + 1u) % UART_RX_QUEUE_SIZE);
    s_rx_count--;
    __set_PRIMASK(mask);
    return true;
}

void UART_sendTelemetry(const ProtoTelemetry *telemetry, uint8_t seq)
{
    if (telemetry == NULL) return;
    send_frame(PROTO_CMD_TELEMETRY, (const uint8_t *)telemetry,
               (uint8_t)sizeof(ProtoTelemetry), seq);
}

void UART_sendConfig(const ProtoConfig *config, uint8_t seq)
{
    if (config == NULL) return;
    send_frame(PROTO_CMD_CONFIG, (const uint8_t *)config,
               (uint8_t)sizeof(ProtoConfig), seq);
}

void UART_sendAck(uint8_t seq, uint8_t acked_cmd, uint8_t status)
{
    ProtoAck ack;
    ack.acked_cmd = acked_cmd;
    ack.status = status;
    send_frame(PROTO_CMD_ACK, (const uint8_t *)&ack,
               (uint8_t)sizeof(ProtoAck), seq);
}

void UART_sendEventPump(uint8_t pump_id, bool commanded_state,
                        bool actual_state, uint32_t duration_sec)
{
    ProtoEvent ev;
    ev.pump_id = pump_id;
    ev.commanded = commanded_state ? 1u : 0u;
    ev.actual = actual_state ? 1u : 0u;
    ev.duration_s = duration_sec;
    send_frame(PROTO_CMD_EVENT, (const uint8_t *)&ev,
               (uint8_t)sizeof(ProtoEvent), 0);
}

void UART_sendSensorEvent(const ProtoSensorEvent *event)
{
    if (event == NULL) return;
    send_frame(PROTO_CMD_SENSOR_EVENT, (const uint8_t *)event,
               (uint8_t)sizeof(ProtoSensorEvent), 0);
}
