#include "uart.h"
#include "telemetry.h"

#include <SoftwareSerial.h>
#include <string.h>

#define UART_RX_PIN 12
#define UART_TX_PIN 14
#define UART_TX_QUEUE_SIZE 4u
#define UART_ACK_TIMEOUT_MS 500u
#define UART_ACK_TRIES 3u

static SoftwareSerial swSerial(UART_RX_PIN, UART_TX_PIN);

ProtoTelemetry g_telemetry;
ProtoConfig    g_stm32_config;
bool           g_config_dirty = false;
bool           g_config_valid = false;
bool           g_stm32_online = false;
uint32_t       g_last_stm32_ms = 0;

/* ------------------------------------------------------------------------- */
/* CRC8                                                                      */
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
    for (uint8_t i = 0; i < len; i++) crc = crc8_update(crc, payload[i]);
    return crc;
}

/* ------------------------------------------------------------------------- */
/* Command queue / ACK tracking                                              */
/* ------------------------------------------------------------------------- */

struct PendingCommand {
    uint8_t cmd;
    uint8_t seq;
    uint8_t len;
    uint8_t payload[PROTO_MAX_PAYLOAD];
    uint8_t tries;
    uint32_t sent_ms;
};

static PendingCommand s_queue[UART_TX_QUEUE_SIZE];
static uint8_t s_q_head = 0;
static uint8_t s_q_tail = 0;
static uint8_t s_q_count = 0;

static bool s_waiting = false;
static PendingCommand s_waiting_cmd;
static uint8_t s_next_seq = 1;

static void send_pending(const PendingCommand &pc)
{
    uint8_t frame[PROTO_MAX_FRAME];
    uint8_t idx = 0;

    frame[idx++] = PROTO_SOF;
    frame[idx++] = PROTO_VERSION;
    frame[idx++] = pc.len;
    frame[idx++] = pc.seq;
    frame[idx++] = pc.cmd;
    if (pc.len) {
        memcpy(&frame[idx], pc.payload, pc.len);
        idx = (uint8_t)(idx + pc.len);
    }
    frame[idx++] = crc8_calc(PROTO_VERSION, pc.len, pc.seq, pc.cmd, pc.payload);

    swSerial.write(frame, idx);
    swSerial.flush();
}

static void start_next(void)
{
    if (s_waiting || s_q_count == 0) return;

    s_waiting_cmd = s_queue[s_q_tail];
    s_q_tail = (uint8_t)((s_q_tail + 1u) % UART_TX_QUEUE_SIZE);
    s_q_count--;
    s_waiting_cmd.tries = 1;
    s_waiting_cmd.sent_ms = millis();
    s_waiting = true;
    send_pending(s_waiting_cmd);
}

static void enqueue(uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    if (len > PROTO_MAX_PAYLOAD || s_q_count >= UART_TX_QUEUE_SIZE) return;

    PendingCommand &pc = s_queue[s_q_head];
    pc.cmd = cmd;
    pc.seq = s_next_seq++;
    if (s_next_seq == 0) s_next_seq = 1;
    pc.len = len;
    if (len) memcpy(pc.payload, payload, len);

    s_q_head = (uint8_t)((s_q_head + 1u) % UART_TX_QUEUE_SIZE);
    s_q_count++;
    start_next();
}

static void process_queue(void)
{
    if (!s_waiting) {
        start_next();
        return;
    }

    if ((millis() - s_waiting_cmd.sent_ms) < UART_ACK_TIMEOUT_MS) return;

    if (s_waiting_cmd.tries < UART_ACK_TRIES) {
        s_waiting_cmd.tries++;
        s_waiting_cmd.sent_ms = millis();
        send_pending(s_waiting_cmd);
    } else {
        s_waiting = false;
        start_next();
    }
}

/* ------------------------------------------------------------------------- */
/* RX parser                                                                 */
/* ------------------------------------------------------------------------- */

enum RxState {
    RX_WAIT_SOF = 0,
    RX_WAIT_VER,
    RX_WAIT_LEN,
    RX_WAIT_SEQ,
    RX_WAIT_CMD,
    RX_WAIT_PAYLOAD,
    RX_WAIT_CRC
};

static RxState s_state = RX_WAIT_SOF;
static uint8_t s_ver, s_len, s_seq, s_cmd, s_idx;
static uint8_t s_payload[PROTO_MAX_PAYLOAD];

static void reset_parser(void)
{
    s_state = RX_WAIT_SOF;
    s_idx = 0;
}

static void handle_frame(uint8_t cmd, uint8_t len, uint8_t seq)
{


    switch (cmd) {
    case PROTO_CMD_TELEMETRY:
        if (len == sizeof(ProtoTelemetry)) {
            g_last_stm32_ms = millis();
            g_stm32_online = true;
            memcpy(&g_telemetry, s_payload, sizeof(ProtoTelemetry));
            Telemetry_OnFrame(g_telemetry);
            if (s_waiting && s_waiting_cmd.cmd == PROTO_CMD_GET_STATE &&
                s_waiting_cmd.seq == seq) {
                s_waiting = false;
                start_next();
            }
        }
        break;

    case PROTO_CMD_CONFIG:
        if ((len == sizeof(ProtoConfig) && s_payload[0] == 4) ||
            (len == 27 && s_payload[0] == 3) ||
            (len == 23 && s_payload[0] == 2)) {
            memset(&g_stm32_config, 0, sizeof(g_stm32_config));
            memcpy(&g_stm32_config, s_payload, len);
            g_config_valid = g_config_dirty = true;
            if (s_waiting && s_waiting_cmd.cmd == PROTO_CMD_GET_CONFIG &&
                s_waiting_cmd.seq == seq) {
                s_waiting = false;
                start_next();
            }
        }
        break;

    case PROTO_CMD_EVENT:
        if (len == sizeof(ProtoEvent)) {
            ProtoEvent ev;
            memcpy(&ev, s_payload, sizeof(ev));
            Telemetry_OnEvent(ev);
        }
        break;

    case PROTO_CMD_SENSOR_EVENT:
        if (len == sizeof(ProtoSensorEvent)) {
            ProtoSensorEvent ev;
            memcpy(&ev, s_payload, sizeof(ev));
            Telemetry_OnSensorEvent(ev);
        }
        break;

    case PROTO_CMD_ACK:
        if (len == sizeof(ProtoAck)) {
            ProtoAck ack;
            memcpy(&ack, s_payload, sizeof(ack));
            if (s_waiting && s_waiting_cmd.seq == seq &&
                s_waiting_cmd.cmd == ack.acked_cmd) {
                s_waiting = false;
                start_next();
            }
        }
        break;

    default:
        break;
    }
}

static void feed(uint8_t byte)
{
    switch (s_state) {
    case RX_WAIT_SOF:
        if (byte == PROTO_SOF) s_state = RX_WAIT_VER;
        break;

    case RX_WAIT_VER:
        if (byte != PROTO_VERSION) { reset_parser(); break; }
        s_ver = byte;
        s_state = RX_WAIT_LEN;
        break;

    case RX_WAIT_LEN:
        if (byte > PROTO_MAX_PAYLOAD) { reset_parser(); break; }
        s_len = byte;
        s_state = RX_WAIT_SEQ;
        break;

    case RX_WAIT_SEQ:
        s_seq = byte;
        s_state = RX_WAIT_CMD;
        break;

    case RX_WAIT_CMD:
        s_cmd = byte;
        s_idx = 0;
        s_state = (s_len == 0) ? RX_WAIT_CRC : RX_WAIT_PAYLOAD;
        break;

    case RX_WAIT_PAYLOAD:
        s_payload[s_idx++] = byte;
        if (s_idx >= s_len) s_state = RX_WAIT_CRC;
        break;

    case RX_WAIT_CRC:
        if (crc8_calc(s_ver, s_len, s_seq, s_cmd, s_payload) == byte) {
            handle_frame(s_cmd, s_len, s_seq);
        }
        reset_parser();
        break;

    default:
        reset_parser();
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void UART_Init(void)
{
    swSerial.begin(19200);
    swSerial.listen();
    reset_parser();
    s_q_head = s_q_tail = s_q_count = 0;
    s_waiting = false;
    s_next_seq = 1;
    g_last_stm32_ms = millis();
    g_stm32_online = false;
}

void UART_Loop(void)
{
    while (swSerial.available()) {
        feed((uint8_t)swSerial.read());
    }

    if (millis() - g_last_stm32_ms > 3000) {
        g_stm32_online = g_config_valid = false;
    }

    process_queue();
}

void UART_RequestConfig(void)
{
    enqueue(PROTO_CMD_GET_CONFIG, nullptr, 0);
}

void UART_RequestState(void)
{
    enqueue(PROTO_CMD_GET_STATE, nullptr, 0);
}

void UART_SetConfig(const ProtoConfig &cfg)
{
    enqueue(PROTO_CMD_SET_CONFIG, (const uint8_t *)&cfg, sizeof(cfg));
}

void UART_SetPumpMode(uint8_t mode)
{
    enqueue(PROTO_CMD_SET_PUMP_MODE, &mode, 1);
}

void UART_SetWatering(uint8_t on)
{
    enqueue(PROTO_CMD_SET_WATERING, &on, 1);
}

void UART_SetLock(uint8_t command)
{
    enqueue(PROTO_CMD_SET_LOCK, &command, 1);
}

void UART_SetPriority(uint8_t priority)
{
    enqueue(PROTO_CMD_SET_PRIORITY, &priority, 1);
}

void UART_ClearFaults(uint8_t mask)
{
    enqueue(PROTO_CMD_CLEAR_FAULTS, &mask, 1);
}
