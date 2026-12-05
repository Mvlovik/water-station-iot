#ifndef INC_XDB401_H_
#define INC_XDB401_H_

#include "stm32f0xx_hal.h"
#include <stdint.h>
#include <stdbool.h>
#include <math.h>

#define XDB401_I2C_ADDR     (0x7F << 1)
/* XDB401 0-0.5 MPa (5 bar) per the board sensor */
#define XDB401_FULLSCALE    0.5f
#define XDB401_FILTER_SIZE  5
#define XDB401_RECOVERY_THRESHOLD  8u

#define I2C_RECOVERY_STEP_MS      1u
#define I2C_RECOVERY_CLOCK_PULSES 9u

/* Не долбим шину каждую итерацию, если датчик не отвечает */
#define XDB401_RETRY_INTERVAL_MS   100u
/* Через сколько подряд неудач считаем датчик неисправным/отключённым */
#define XDB401_FAIL_THRESHOLD      5u
#define XDB401_MAX_STEP_BAR        2.0f
#define XDB401_PLAUSIBILITY_OVERRIDE  3u
/* Если валидных чтений нет дольше этого времени - данные невалидны */
#define XDB401_VALID_TIMEOUT_MS    3000u

/* Подтверждение восстановления: столько валидных чтений/времени */
#define XDB401_HEALTHY_SAMPLES     10u
#define XDB401_HEALTHY_MS          5000u

/* Насос работает, а давление не меняется - авария */
#define XDB401_FROZEN_RUN_MS       10000u
/* Насос стоит: долго неизменные данные - только предупреждение */
#define XDB401_FROZEN_IDLE_MS      60000u

/* Backoff попыток восстановления шины */
#define XDB401_RECOVERY_BACKOFF_MIN_MS 500u
#define XDB401_RECOVERY_BACKOFF_MAX_MS 5000u

/* Пока датчик не восстановлен, раз в 5 минут пишем heartbeat */
#define XDB401_HEARTBEAT_MS        300000u

#define XDB401_EVENT_QUEUE_SIZE    4u

typedef enum {
    XDB401_IDLE = 0,
    XDB401_WAITING_CONVERSION,
    XDB401_WAITING_READY,
    XDB401_RECOVERING
} XDB401_State;

typedef enum {
    RECOVERY_PHASE_SETUP = 0,
    RECOVERY_PHASE_CLOCK_LOW,
    RECOVERY_PHASE_CLOCK_HIGH,
    RECOVERY_PHASE_STOP_SDA_LOW,
    RECOVERY_PHASE_STOP_SCL_HIGH,
    RECOVERY_PHASE_STOP_SDA_HIGH,
    RECOVERY_PHASE_RESTORE,
    RECOVERY_PHASE_DONE
} I2CRecoveryPhase;

typedef enum {
    XDB401_HEALTH_BOOT = 0,
    XDB401_HEALTH_OK,
    XDB401_HEALTH_SUSPECT,
    XDB401_HEALTH_FAULT,
    XDB401_HEALTH_RECOVERING,
    XDB401_HEALTH_RECOVERED_PENDING
} XDB401_Health;

typedef enum {
    XDB401_REASON_NONE = 0,
    XDB401_REASON_I2C,
    XDB401_REASON_STALE,
    XDB401_REASON_FROZEN,
    XDB401_REASON_IMPLAUSIBLE
} XDB401_Reason;

typedef enum {
    XDB401_EVT_NONE = 0,
    XDB401_EVT_FAULT,
    XDB401_EVT_RECOVERED,
    XDB401_EVT_FROZEN_WARN,
    XDB401_EVT_STILL_FAULT,
    XDB401_EVT_RECOVERING
} XDB401_EventType;

typedef struct {
    XDB401_EventType type;
    XDB401_Reason    reason;
    uint8_t          flags;
    uint8_t          recoveryCount;
    uint16_t         pressureCbar;
    uint32_t         durationS;
    uint32_t         rawPressure;
} XDB401_Event;

typedef struct {
    I2C_HandleTypeDef *hi2c;

    float pressureHistory[XDB401_FILTER_SIZE];
    uint8_t historyIndex;
    uint8_t historyCount;

    XDB401_State state;
    uint32_t     convStartTick;
    uint32_t     lastAttemptTick;
    uint32_t     readyCheckTick;
    uint8_t      readyChecks;
    uint8_t      consecutiveFailures;
    uint8_t      implausibleStreak;
    bool         hasValidReading;
    uint32_t     lastValidReadTick;

    uint32_t lastRawPressure;
    uint32_t lastRawChangeTick;
    uint32_t lastTempRaw;
    uint32_t lastTempChangeTick;
    bool     frozen;
    bool     frozenWarned;

    XDB401_Health health;
    XDB401_Reason faultReason;
    uint32_t      faultStartTick;
    uint32_t      faultRawPressure;
    uint32_t      faultRawTemp;
    bool          rawChangedSinceFault;
    bool          tempChangedSinceFault;
    bool          faultPumpRunning;
    uint32_t      healthSinceTick;
    uint8_t       healthSamples;
    uint32_t      lastHeartbeatTick;
    bool          recoveryLogged;

    uint8_t  recoveryPhase;
    uint8_t  recoveryClockCount;
    uint32_t recoveryStepTick;
    uint32_t lastRecoveryTick;
    uint32_t recoveryBackoffMs;
    uint8_t  recoveryCount;

    bool pumpRunning;

    XDB401_Event events[XDB401_EVENT_QUEUE_SIZE];
    uint8_t      eventHead;
    uint8_t      eventTail;
    uint8_t      eventCount;

    float lastPressureBar;
    float lastTemperatureC;
} XDB401_Handle;

void XDB401_Init(XDB401_Handle *dev, I2C_HandleTypeDef *hi2c);
void XDB401_SetPumpRunning(XDB401_Handle *dev, bool running);
HAL_StatusTypeDef XDB401_Poll(XDB401_Handle *dev);
bool XDB401_ConsumeEvent(XDB401_Handle *dev, XDB401_Event *out);

XDB401_Health XDB401_GetHealth(const XDB401_Handle *dev);
XDB401_Reason XDB401_GetFaultReason(const XDB401_Handle *dev);
uint8_t XDB401_GetRecoveryCount(const XDB401_Handle *dev);

bool XDB401_IsDataValid(const XDB401_Handle *dev);
bool XDB401_IsStale(const XDB401_Handle *dev, uint32_t timeoutMs);
bool XDB401_IsFrozen(const XDB401_Handle *dev);

#endif /* INC_XDB401_H_ */
