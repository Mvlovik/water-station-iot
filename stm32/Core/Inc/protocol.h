#ifndef INC_PROTOCOL_H_
#define INC_PROTOCOL_H_

#include <stdint.h>

/*
 * Water station UART protocol v2.
 *
 * Frame:
 *   0xAA | VER | LEN | SEQ | CMD | PAYLOAD[LEN] | CRC8
 *
 * CRC8: MSB-first, poly 0x31, init 0. Calculated over
 * VER, LEN, SEQ, CMD and PAYLOAD.
 */

#define PROTO_SOF              0xAAu
#define PROTO_VERSION          0x02u
#define PROTO_MAX_PAYLOAD      32u
#define PROTO_MAX_FRAME        (6u + PROTO_MAX_PAYLOAD)

typedef enum {
    PROTO_CMD_TELEMETRY      = 0x01,
    PROTO_CMD_EVENT          = 0x02,
    PROTO_CMD_CONFIG         = 0x03,
    PROTO_CMD_SENSOR_EVENT   = 0x04,

    PROTO_CMD_GET_CONFIG     = 0x10,
    PROTO_CMD_SET_CONFIG     = 0x11,
    PROTO_CMD_SET_PUMP_MODE  = 0x12,
    PROTO_CMD_SET_WATERING   = 0x13,
    PROTO_CMD_SET_PRIORITY   = 0x14,
    PROTO_CMD_CLEAR_FAULTS   = 0x15,
    PROTO_CMD_GET_STATE      = 0x16,
    PROTO_CMD_SET_LOCK       = 0x17,

    PROTO_CMD_ACK            = 0x80
} ProtoCmd;

typedef enum {
    PROTO_ACK_OK        = 0,
    PROTO_ACK_BAD_LEN   = 1,
    PROTO_ACK_BAD_VALUE = 2,
    PROTO_ACK_BUSY      = 3,
    PROTO_ACK_INTERNAL  = 4
} ProtoAckStatus;

typedef enum {
    PROTO_PUMP_MODE_AUTO      = 0,
    PROTO_PUMP_MODE_FILL      = 1,
    PROTO_PUMP_MODE_WAIT_LOW  = 2,
    PROTO_PUMP_MODE_DISABLED  = 3
} ProtoPumpMode;

typedef enum {
    PROTO_PRIORITY_PUMP     = 0,
    PROTO_PRIORITY_WATERING = 1
} ProtoPriority;

/* pumpFaults */
#define PROTO_PF_VOLTAGE (1u << 4)
#define PROTO_WF_VOLTAGE (1u << 3)
#define PROTO_PF_TIMEOUT    (1u << 0)
#define PROTO_PF_PRESSURE   (1u << 1)
#define PROTO_PF_CURRENT    (1u << 2)
#define PROTO_PF_STICKING   (1u << 3)

/* wateringFaults */
#define PROTO_WF_CURRENT    (1u << 0)
#define PROTO_WF_STICKING   (1u << 1)
#define PROTO_WF_TIMEOUT    (1u << 2)

/* telemetry.flags */
// SET_LOCK: one target bit plus bit 7 to lock. Telemetry: priority bit 0,
// bit 7 indicates support, bits 1..3 contain the persisted lock mask.
#define LOCK_STATION 1u
#define LOCK_PUMP    2u
#define LOCK_WATER   4u
#define LOCK_ALL     7u
#define LOCK_SET     0x80u

#define PROTO_FLAG_PUMP_ACTUAL      (1u << 0)
#define PROTO_FLAG_WATER_ACTUAL     (1u << 1)
#define PROTO_FLAG_PUMP_REQUESTED   (1u << 2)
#define PROTO_FLAG_WATER_REQUESTED  (1u << 3)
#define PROTO_FLAG_PRESSURE_VALID   (1u << 4)
#define PROTO_FLAG_BUTTON_HOLD      (1u << 5)
#define PROTO_FLAG_TEMP_VALID       (1u << 6)
#define PROTO_FLAG_PRESSURE_STATIC  (1u << 7)

/* SENSOR_EVENT.event */
typedef enum {
    PROTO_SENSOR_EVT_FAULT       = 1,
    PROTO_SENSOR_EVT_RECOVERED   = 2,
    PROTO_SENSOR_EVT_FROZEN_WARN = 3,
    PROTO_SENSOR_EVT_STILL_FAULT = 4,
    PROTO_SENSOR_EVT_RECOVERING  = 5
} ProtoSensorEventType;

/* SENSOR_EVENT.reason */
typedef enum {
    PROTO_SENSOR_REASON_NONE       = 0,
    PROTO_SENSOR_REASON_I2C        = 1,
    PROTO_SENSOR_REASON_STALE      = 2,
    PROTO_SENSOR_REASON_FROZEN     = 3,
    PROTO_SENSOR_REASON_IMPLAUSIBLE = 4
} ProtoSensorReason;

/* SENSOR_EVENT.flags */
#define PROTO_SENSOR_FLAG_PRESSURE_VALID (1u << 0)
#define PROTO_SENSOR_FLAG_PUMP_ACTUAL    (1u << 1)
#define PROTO_SENSOR_FLAG_PUMP_REQUESTED (1u << 2)

#pragma pack(push, 1)

typedef struct {
    uint16_t pressure_cbar;         /* 0.01 bar */
    int16_t  pump_current_ma;
    int16_t  watering_current_ma;
    int16_t  temperature_cc;        /* 0.01 deg C */
    uint8_t  pump_faults;
    uint8_t  watering_faults;
    uint8_t  pump_mode;
    uint8_t  priority;
    uint8_t  flags;
    uint32_t tick_ms;
    uint16_t mains_dv;         /* 0.1 V RMS */
    uint16_t adc_rms_x10;      /* 0.1 count, 65535 invalid */
    uint8_t mains_status;      /* 0 uncalibrated, 1 OK, 2 low, 3 high, 4 invalid */
} ProtoTelemetry;

typedef struct {
    uint8_t  version;
    uint16_t pressure_on_cbar;
    uint16_t pressure_off_cbar;
    uint32_t pump_max_time_s;
    uint16_t pump_current_min_ca;   /* 0.01 A */
    uint16_t pump_current_max_ca;
    uint16_t watering_current_min_ca;
    uint16_t watering_current_max_ca;
    uint16_t vmin, vmax;       /* inclusive range in volts */
    uint16_t vgain;            /* mains mV per ADC count, 0 until calibrated */
    uint8_t pumpTrip, waterTrip, lowDelay, highDelay; /* 0.1 A, 0.1 s */
    uint8_t protections;
} ProtoConfig;

typedef struct {
    uint8_t acked_cmd;
    uint8_t status;
} ProtoAck;

typedef struct {
    uint8_t  pump_id;
    uint8_t  commanded;
    uint8_t  actual;
    uint32_t duration_s;
} ProtoEvent;

typedef struct {
    uint8_t  event;
    uint8_t  reason;
    uint8_t  flags;
    uint8_t  recovery_count;
    uint16_t pressure_cbar;       /* 0.01 bar, last known */
    uint16_t reserved;
    uint32_t duration_s;          /* fault age or static age */
    uint32_t raw_pressure;        /* last 24-bit raw value */
} ProtoSensorEvent;

#pragma pack(pop)

_Static_assert(sizeof(ProtoTelemetry) == 22, "ProtoTelemetry size");
_Static_assert(sizeof(ProtoConfig) == 28, "ProtoConfig size");
_Static_assert(sizeof(ProtoAck) == 2, "ProtoAck size");
_Static_assert(sizeof(ProtoEvent) == 7, "ProtoEvent size");
_Static_assert(sizeof(ProtoSensorEvent) == 16, "ProtoSensorEvent size");

#endif /* INC_PROTOCOL_H_ */
