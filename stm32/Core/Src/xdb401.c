#include "xdb401.h"
#include <string.h>
#include "main.h"

#define XDB401_CONVERSION_MS 40

/* Таймаут одной I2C-операции. 3 байта на 100 кГц ~ 0.5 мс,
   100 мс было слишком много: блокировало главный цикл при зависшей шине */
#ifndef XDB401_I2C_TIMEOUT_MS
#define XDB401_I2C_TIMEOUT_MS      20u
#endif

/* Сколько шагов (по I2C_RECOVERY_STEP_MS) ждём отпускания SCL (clock stretching) */
#define I2C_RECOVERY_STRETCH_STEPS 20u

#define I2C_RECOVERY_PORT   GPIOB
#define I2C_SCL_PIN         GPIO_PIN_6
#define I2C_SDA_PIN         GPIO_PIN_7

static uint32_t _elapsed(uint32_t now, uint32_t since)
{
    return now - since;
}

static float _convertPressure(uint32_t adcValue) {
    float norm;
    if (adcValue >= 8388608UL) {
        norm = (adcValue - 16777216.0f) / 8388608.0f;
    } else {
        norm = (float)adcValue / 8388608.0f;
    }
    return norm * XDB401_FULLSCALE;  // MPa
}

static float _convertTemperature(uint16_t adcValue) {
    if (adcValue >= 32768) {
        return (adcValue - 65536.0f) / 256.0f;
    }
    return (float)adcValue / 256.0f;
}

static void _pushEvent(XDB401_Handle *dev, XDB401_EventType type,
                       XDB401_Reason reason, uint32_t durationS)
{
    XDB401_Event ev;
    ev.type = type;
    ev.reason = reason;
    ev.flags = (XDB401_IsDataValid(dev) ? 0x01u : 0x00u) |
               (dev->pumpRunning ? 0x02u : 0x00u);
    ev.recoveryCount = dev->recoveryCount;
    float p = dev->lastPressureBar;
    if (p < 0.0f) p = 0.0f;
    if (p > 655.35f) p = 655.35f;
    ev.pressureCbar = (uint16_t)(p * 100.0f + 0.5f);
    ev.durationS = durationS;
    ev.rawPressure = dev->lastRawPressure;

    if (dev->eventCount >= XDB401_EVENT_QUEUE_SIZE) {
        dev->eventTail = (uint8_t)((dev->eventTail + 1u) % XDB401_EVENT_QUEUE_SIZE);
        dev->eventCount--;
    }
    dev->events[dev->eventHead] = ev;
    dev->eventHead = (uint8_t)((dev->eventHead + 1u) % XDB401_EVENT_QUEUE_SIZE);
    dev->eventCount++;
}

static void _enterFault(XDB401_Handle *dev, XDB401_Reason reason, uint32_t now)
{
    bool already = (dev->health == XDB401_HEALTH_FAULT ||
                    dev->health == XDB401_HEALTH_RECOVERING);

    if (already) {
        /* Связь уже потеряна; если проявилось зависание - отдельно
           предупреждаем и ужесточаем условие восстановления. */
        if (reason == XDB401_REASON_FROZEN &&
            dev->faultReason != XDB401_REASON_FROZEN) {
            dev->faultReason = XDB401_REASON_FROZEN;
            dev->frozen = true;
            _pushEvent(dev, XDB401_EVT_FROZEN_WARN, XDB401_REASON_FROZEN,
                       _elapsed(now, dev->lastRawChangeTick) / 1000u);
        }
        return;
    }

    dev->health = XDB401_HEALTH_FAULT;
    dev->faultReason = reason;
    dev->frozen = (reason == XDB401_REASON_FROZEN);
    dev->faultStartTick = now;
    dev->faultRawPressure = dev->lastRawPressure;
    dev->faultRawTemp = dev->lastTempRaw;
    dev->rawChangedSinceFault = false;
    dev->tempChangedSinceFault = false;
    dev->faultPumpRunning = dev->pumpRunning;
    dev->healthSinceTick = 0;
    dev->healthSamples = 0;
    dev->frozenWarned = false;
    dev->recoveryLogged = false;
    dev->recoveryBackoffMs = XDB401_RECOVERY_BACKOFF_MIN_MS;
    dev->lastRecoveryTick = now - XDB401_RECOVERY_BACKOFF_MIN_MS;
    dev->lastHeartbeatTick = now;

    /* Старые данные могли быть искажены - фильтр начинаем заново. */
    dev->historyIndex = 0;
    dev->historyCount = 0;
    dev->implausibleStreak = XDB401_PLAUSIBILITY_OVERRIDE;

    if (dev->consecutiveFailures < XDB401_FAIL_THRESHOLD) {
        dev->consecutiveFailures = XDB401_FAIL_THRESHOLD;
    }

    uint32_t duration = 0;
    if (reason == XDB401_REASON_FROZEN) {
        duration = _elapsed(now, dev->lastRawChangeTick) / 1000u;
    }
    _pushEvent(dev, XDB401_EVT_FAULT, reason, duration);
}

static bool _recoveryDataOk(const XDB401_Handle *dev)
{
    if (dev->faultReason == XDB401_REASON_FROZEN) {
        /* Замороженное давление нельзя считать восстановленным,
           пока 24-битный отсчёт реально не изменился. */
        return dev->rawChangedSinceFault;
    }
    if ((dev->pumpRunning || dev->faultPumpRunning) &&
        !dev->rawChangedSinceFault) {
        /* Авария случилась при работающем насосе - давление обязано
           было отреагировать, иначе это всё равно замороженные данные. */
        return false;
    }
    return true;
}

static void _markRecovered(XDB401_Handle *dev, uint32_t now)
{
    uint32_t duration = dev->faultStartTick
                      ? _elapsed(now, dev->faultStartTick) / 1000u
                      : 0u;
    dev->health = XDB401_HEALTH_OK;
    dev->faultReason = XDB401_REASON_NONE;
    dev->frozen = false;
    dev->frozenWarned = false;
    dev->healthSamples = 0;
    dev->healthSinceTick = 0;
    dev->recoveryBackoffMs = XDB401_RECOVERY_BACKOFF_MIN_MS;
    _pushEvent(dev, XDB401_EVT_RECOVERED, XDB401_REASON_NONE, duration);
}

static void _healthOnValidSample(XDB401_Handle *dev, uint32_t now)
{
    if (dev->health == XDB401_HEALTH_FAULT ||
        dev->health == XDB401_HEALTH_RECOVERING) {
        dev->health = XDB401_HEALTH_RECOVERED_PENDING;
        dev->healthSinceTick = now;
        dev->healthSamples = 0;
        dev->frozen = (dev->faultReason == XDB401_REASON_FROZEN &&
                       !dev->rawChangedSinceFault);
        dev->frozenWarned = false;
    }

    if (dev->health == XDB401_HEALTH_RECOVERED_PENDING) {
        if (dev->healthSamples < 255u) dev->healthSamples++;
        bool timeOk = _elapsed(now, dev->healthSinceTick) >= XDB401_HEALTHY_MS;
        bool samplesOk = dev->healthSamples >= XDB401_HEALTHY_SAMPLES;
        bool dataOk = _recoveryDataOk(dev);
        bool pumpStatic = dev->pumpRunning &&
                          _elapsed(now, dev->lastRawChangeTick) >= XDB401_FROZEN_RUN_MS;

        if (samplesOk && timeOk && dataOk && !pumpStatic) {
            _markRecovered(dev, now);
        } else if (pumpStatic && dev->faultReason != XDB401_REASON_FROZEN) {
            dev->faultReason = XDB401_REASON_FROZEN;
            dev->frozen = true;
            _pushEvent(dev, XDB401_EVT_FROZEN_WARN, XDB401_REASON_FROZEN,
                       _elapsed(now, dev->lastRawChangeTick) / 1000u);
        }
        return;
    }

    if (dev->health == XDB401_HEALTH_SUSPECT ||
        dev->health == XDB401_HEALTH_BOOT) {
        dev->health = XDB401_HEALTH_OK;
    }
}

/* Проверка "давление зависло". Вызывается в IDLE, чтобы работать
   и между успешными чтениями. */
static void _checkFrozen(XDB401_Handle *dev, uint32_t now)
{
    bool pumpStatic = dev->pumpRunning &&
                      _elapsed(now, dev->lastRawChangeTick) >= XDB401_FROZEN_RUN_MS;

    if (pumpStatic) {
        if (dev->health == XDB401_HEALTH_OK ||
            dev->health == XDB401_HEALTH_SUSPECT) {
            dev->frozen = true;
            _enterFault(dev, XDB401_REASON_FROZEN, now);
        } else if (dev->health == XDB401_HEALTH_RECOVERED_PENDING &&
                   dev->faultReason != XDB401_REASON_FROZEN) {
            dev->faultReason = XDB401_REASON_FROZEN;
            dev->frozen = true;
            _pushEvent(dev, XDB401_EVT_FROZEN_WARN, XDB401_REASON_FROZEN,
                       _elapsed(now, dev->lastRawChangeTick) / 1000u);
        }
        return;
    }

    if (!dev->pumpRunning && !dev->frozenWarned &&
        (dev->health == XDB401_HEALTH_OK ||
         dev->health == XDB401_HEALTH_SUSPECT ||
         dev->health == XDB401_HEALTH_RECOVERED_PENDING)) {
        uint32_t lastChange = dev->lastRawChangeTick;
        if (dev->lastTempChangeTick > lastChange) {
            lastChange = dev->lastTempChangeTick;
        }
        if (_elapsed(now, lastChange) >= XDB401_FROZEN_IDLE_MS) {
            dev->frozenWarned = true;
            _pushEvent(dev, XDB401_EVT_FROZEN_WARN, XDB401_REASON_FROZEN,
                       _elapsed(now, lastChange) / 1000u);
        }
    }
}

static void _beginRecovery(XDB401_Handle *dev)
{
    dev->state = XDB401_RECOVERING;
    dev->recoveryPhase = RECOVERY_PHASE_SETUP;
    dev->recoveryClockCount = 0;
    dev->recoveryStepTick = HAL_GetTick();
    dev->health = XDB401_HEALTH_RECOVERING;

    if (!dev->recoveryLogged) {
        dev->recoveryLogged = true;
        _pushEvent(dev, XDB401_EVT_RECOVERING, dev->faultReason,
                   dev->faultStartTick
                     ? _elapsed(HAL_GetTick(), dev->faultStartTick) / 1000u
                     : 0u);
    }
}

/* Неблокирующее восстановление шины I2C.
 * Возвращает true, когда процедура завершена. */
static bool _i2cBusRecoveryStep(XDB401_Handle *dev)
{
    static uint8_t stretchWait = 0;
    uint32_t now = HAL_GetTick();

    /* SETUP и RESTORE выполняются мгновенно, остальные фазы
       требуют паузы I2C_RECOVERY_STEP_MS между переключениями пина */
    if (dev->recoveryPhase != RECOVERY_PHASE_SETUP &&
        dev->recoveryPhase != RECOVERY_PHASE_RESTORE &&
        (now - dev->recoveryStepTick) < I2C_RECOVERY_STEP_MS) {
        return false; /* ждём */
    }
    dev->recoveryStepTick = now;

    GPIO_InitTypeDef gpio = {0};

    switch (dev->recoveryPhase) {

    case RECOVERY_PHASE_SETUP:
        /* Отключаем периферию, чтобы она не мешала ручному управлению */
        __HAL_I2C_DISABLE(dev->hi2c);

        /* ВАЖНО: сначала ставим ODR=1 на обоих пинах (линии отпущены),
           и только потом переключаем в режим выхода. Иначе МК сам
           прижмёт SDA к нулю и датчик не сможет её отпустить. */
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SCL_PIN | I2C_SDA_PIN, GPIO_PIN_SET);

        gpio.Mode  = GPIO_MODE_OUTPUT_OD;
        gpio.Pull  = GPIO_PULLUP;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        gpio.Pin   = I2C_SCL_PIN | I2C_SDA_PIN;
        HAL_GPIO_Init(I2C_RECOVERY_PORT, &gpio);

        dev->recoveryClockCount = 0;
        stretchWait = 0;
        dev->recoveryPhase = RECOVERY_PHASE_CLOCK_LOW;
        break;

    case RECOVERY_PHASE_CLOCK_LOW:
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SCL_PIN, GPIO_PIN_RESET); // SCL = 0
        dev->recoveryPhase = RECOVERY_PHASE_CLOCK_HIGH;
        break;

    case RECOVERY_PHASE_CLOCK_HIGH:
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SCL_PIN, GPIO_PIN_SET);      // SCL = 1

        /* Если SCL не поднялась - кто-то её держит (clock stretching / помеха).
           Подождём немного, но не бесконечно. */
        if (HAL_GPIO_ReadPin(I2C_RECOVERY_PORT, I2C_SCL_PIN) == GPIO_PIN_RESET &&
            stretchWait < I2C_RECOVERY_STRETCH_STEPS) {
            stretchWait++;
            break;
        }
        stretchWait = 0;

        dev->recoveryClockCount++;

        /* Выходим раньше, если датчик отпустил SDA, либо отсчитали все такты */
        if (HAL_GPIO_ReadPin(I2C_RECOVERY_PORT, I2C_SDA_PIN) == GPIO_PIN_SET ||
            dev->recoveryClockCount >= I2C_RECOVERY_CLOCK_PULSES) {
            dev->recoveryPhase = RECOVERY_PHASE_STOP_SDA_LOW;
        } else {
            dev->recoveryPhase = RECOVERY_PHASE_CLOCK_LOW;
        }
        break;

    case RECOVERY_PHASE_STOP_SDA_LOW:
        /* Сначала SCL=0, затем SDA=0, чтобы не получить ложный START на SCL=1 */
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SCL_PIN, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SDA_PIN, GPIO_PIN_RESET);    // SDA = 0
        dev->recoveryPhase = RECOVERY_PHASE_STOP_SCL_HIGH;
        break;

    case RECOVERY_PHASE_STOP_SCL_HIGH:
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SCL_PIN, GPIO_PIN_SET);      // SCL = 1
        dev->recoveryPhase = RECOVERY_PHASE_STOP_SDA_HIGH;
        break;

    case RECOVERY_PHASE_STOP_SDA_HIGH:
        HAL_GPIO_WritePin(I2C_RECOVERY_PORT, I2C_SDA_PIN, GPIO_PIN_SET);      // SDA = 1 (STOP)
        dev->recoveryPhase = RECOVERY_PHASE_RESTORE;
        break;

    case RECOVERY_PHASE_RESTORE:
        gpio.Mode      = GPIO_MODE_AF_OD;
        gpio.Pull      = GPIO_PULLUP;
        gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
        gpio.Alternate = GPIO_AF1_I2C1;
        gpio.Pin       = I2C_SCL_PIN | I2C_SDA_PIN;
        HAL_GPIO_Init(I2C_RECOVERY_PORT, &gpio);

        __HAL_RCC_I2C1_FORCE_RESET();
        __HAL_RCC_I2C1_RELEASE_RESET();

        /* Если предыдущая транзакция оборвалась посреди работы,
           хэндл может остаться залоченным */
        dev->hi2c->Lock  = HAL_UNLOCKED;
        dev->hi2c->State = HAL_I2C_STATE_RESET;
        MX_I2C1_Init();

        dev->recoveryPhase = RECOVERY_PHASE_DONE;
        return true;

    default:
        dev->recoveryPhase = RECOVERY_PHASE_DONE;
        return true;
    }

    return false;
}

static float _applyFilter(XDB401_Handle *dev, float newValue) {
    dev->pressureHistory[dev->historyIndex] = newValue;
    dev->historyIndex = (dev->historyIndex + 1) % XDB401_FILTER_SIZE;

    if (dev->historyCount < XDB401_FILTER_SIZE) dev->historyCount++;

    float sum = 0;
    for (uint8_t i = 0; i < dev->historyCount; i++) {
        sum += dev->pressureHistory[i];
    }
    return sum / dev->historyCount;
}

void XDB401_Init(XDB401_Handle *dev, I2C_HandleTypeDef *hi2c) {
    memset(dev, 0, sizeof(*dev));
    dev->hi2c = hi2c;

    uint32_t now = HAL_GetTick();
    dev->state = XDB401_IDLE;
    dev->lastValidReadTick = now;
    dev->lastRawChangeTick = now;
    dev->lastTempChangeTick = now;
    dev->health = XDB401_HEALTH_BOOT;
    dev->faultReason = XDB401_REASON_NONE;
    dev->recoveryPhase = RECOVERY_PHASE_SETUP;
    dev->recoveryBackoffMs = XDB401_RECOVERY_BACKOFF_MIN_MS;
    dev->lastRecoveryTick = now - XDB401_RECOVERY_BACKOFF_MIN_MS;
    dev->lastHeartbeatTick = now;
}

void XDB401_SetPumpRunning(XDB401_Handle *dev, bool running) {
    if (running != dev->pumpRunning) {
        /* Новый цикл - даём полный таймаут на изменение давления. */
        dev->lastRawChangeTick = HAL_GetTick();
    }
    dev->pumpRunning = running;
}

static void _countFailure(XDB401_Handle *dev) {
    if (dev->consecutiveFailures < 255) dev->consecutiveFailures++;
}

static HAL_StatusTypeDef _startConversion(XDB401_Handle *dev) {
    uint8_t cmd[2] = {0x30, 0x0A};
    HAL_StatusTypeDef status = HAL_I2C_Master_Transmit(dev->hi2c, XDB401_I2C_ADDR, cmd, 2,
                                                       XDB401_I2C_TIMEOUT_MS);
    if (status != HAL_OK) {
        _countFailure(dev);
        return status;
    }

    dev->state = XDB401_WAITING_CONVERSION;
    dev->convStartTick = HAL_GetTick();
    return HAL_BUSY;
}

static HAL_StatusTypeDef _readStatus(XDB401_Handle *dev, uint8_t *status) {
    uint8_t reg = 0x30;
    HAL_StatusTypeDef st = HAL_I2C_Master_Transmit(dev->hi2c, XDB401_I2C_ADDR, &reg, 1,
                                                   XDB401_I2C_TIMEOUT_MS);
    if (st != HAL_OK) return st;
    return HAL_I2C_Master_Receive(dev->hi2c, XDB401_I2C_ADDR, status, 1,
                                  XDB401_I2C_TIMEOUT_MS);
}

static HAL_StatusTypeDef _finishConversion(XDB401_Handle *dev) {
    HAL_StatusTypeDef status;

    uint8_t reg = 0x06;
    uint8_t pressureData[3] = {0};
    status = HAL_I2C_Master_Transmit(dev->hi2c, XDB401_I2C_ADDR, &reg, 1, XDB401_I2C_TIMEOUT_MS);
    if (status != HAL_OK) { dev->state = XDB401_IDLE; _countFailure(dev); return status; }
    status = HAL_I2C_Master_Receive(dev->hi2c, XDB401_I2C_ADDR, pressureData, 3, XDB401_I2C_TIMEOUT_MS);
    if (status != HAL_OK) { dev->state = XDB401_IDLE; _countFailure(dev); return status; }

    /* Давление успешно прочитано - обрабатываем и защёлкиваем СРАЗУ,
       независимо от исхода чтения температуры дальше */
    uint32_t pressureRAW = ((uint32_t)pressureData[0] << 16)
                         | ((uint32_t)pressureData[1] << 8)
                         |  pressureData[2];

    uint32_t now = HAL_GetTick();
    bool firstValid = !dev->hasValidReading;
    bool rawChanged = firstValid || (pressureRAW != dev->lastRawPressure);
    if (rawChanged) {
        dev->lastRawChangeTick = now;
        dev->frozen = false;
        dev->frozenWarned = false;
    }
    dev->lastRawPressure = pressureRAW;

    float pressureMPa    = _convertPressure(pressureRAW);
    float pressureBarRaw = pressureMPa * 10.0f;

    bool plausible = !dev->hasValidReading
                   || (fabsf(pressureBarRaw - dev->lastPressureBar) <= XDB401_MAX_STEP_BAR)
                   || (dev->implausibleStreak >= XDB401_PLAUSIBILITY_OVERRIDE);

    if (!plausible) {
        /* Похоже на помеху на линии, а не реальный скачок давления -
           не пускаем в усредняющий фильтр. I2C-транзакция сама по себе
           успешна, поэтому consecutiveFailures не трогаем. */
        if (dev->implausibleStreak < 255) dev->implausibleStreak++;
        dev->state = XDB401_IDLE;
        return HAL_OK;
    }
    dev->implausibleStreak = 0;

    /* Только принятое (правдоподобное) чтение считается доказательством,
       что датчик после аварии действительно ожил. Сравниваем с raw на
       момент аварии, а не с предыдущим чтением: скачок мог быть отброшен
       фильтром, а следующее значение уже совпадает с ним. */
    if (dev->health == XDB401_HEALTH_FAULT ||
        dev->health == XDB401_HEALTH_RECOVERING ||
        dev->health == XDB401_HEALTH_RECOVERED_PENDING) {
        if (pressureRAW != dev->faultRawPressure) {
            dev->rawChangedSinceFault = true;
        }
    }

    float filtered = _applyFilter(dev, pressureMPa);

    dev->lastPressureBar     = filtered * 10.0f;
    dev->consecutiveFailures = 0;
    dev->hasValidReading     = true;
    dev->lastValidReadTick   = now;

    /* Температура - best-effort. Если не удалось прочитать,
       оставляем предыдущее значение, но НЕ считаем это провалом конверсии. */
    reg = 0x09;
    uint8_t tempData[2] = {0};
    status = HAL_I2C_Master_Transmit(dev->hi2c, XDB401_I2C_ADDR, &reg, 1, XDB401_I2C_TIMEOUT_MS);
    if (status == HAL_OK) {
        status = HAL_I2C_Master_Receive(dev->hi2c, XDB401_I2C_ADDR, tempData, 2, XDB401_I2C_TIMEOUT_MS);
    }
    if (status == HAL_OK) {
        uint16_t tempRAW = ((uint16_t)tempData[0] << 8) | tempData[1];
        if (tempRAW != (uint16_t)dev->lastTempRaw) {
            dev->lastTempChangeTick = now;
            dev->frozenWarned = false;
        }
        if ((dev->health == XDB401_HEALTH_FAULT ||
             dev->health == XDB401_HEALTH_RECOVERING ||
             dev->health == XDB401_HEALTH_RECOVERED_PENDING) &&
            tempRAW != (uint16_t)dev->faultRawTemp) {
            dev->tempChangedSinceFault = true;
        }
        dev->lastTempRaw = tempRAW;
        dev->lastTemperatureC = _convertTemperature(tempRAW);
    }

    _healthOnValidSample(dev, now);
    dev->state = XDB401_IDLE;
    return HAL_OK;
}

HAL_StatusTypeDef XDB401_Poll(XDB401_Handle *dev) {
    uint32_t now = HAL_GetTick();

    /* Пока датчик не восстановлен, раз в 5 минут напоминаем о себе. */
    if ((dev->health == XDB401_HEALTH_FAULT ||
         dev->health == XDB401_HEALTH_RECOVERING ||
         dev->health == XDB401_HEALTH_RECOVERED_PENDING) &&
        _elapsed(now, dev->lastHeartbeatTick) >= XDB401_HEARTBEAT_MS) {
        dev->lastHeartbeatTick = now;
        _pushEvent(dev, XDB401_EVT_STILL_FAULT, dev->faultReason,
                   dev->faultStartTick
                     ? _elapsed(now, dev->faultStartTick) / 1000u
                     : 0u);
    }

    switch (dev->state) {
        case XDB401_IDLE: {
            _checkFrozen(dev, now);

            /* Если связь потеряна, но recovery ещё не наступил - ждём
               порог 8 ошибок, чтобы успеть пометить данные невалидными. */
            if (dev->health == XDB401_HEALTH_FAULT) {
                bool needRecovery = (dev->consecutiveFailures >= XDB401_RECOVERY_THRESHOLD) ||
                                    (_elapsed(now, dev->lastValidReadTick) >= XDB401_VALID_TIMEOUT_MS) ||
                                    dev->frozen;
                if (needRecovery &&
                    _elapsed(now, dev->lastRecoveryTick) >= dev->recoveryBackoffMs) {
                    _beginRecovery(dev);
                    return HAL_BUSY;
                }
            } else {
                /* Ещё не авария, но данные уже пора считать невалидными. */
                if (dev->consecutiveFailures >= XDB401_FAIL_THRESHOLD) {
                    _enterFault(dev, XDB401_REASON_I2C, now);
                } else if (_elapsed(now, dev->lastValidReadTick) >= XDB401_VALID_TIMEOUT_MS) {
                    _enterFault(dev, XDB401_REASON_STALE, now);
                }
            }

            if (dev->consecutiveFailures > 0 &&
                _elapsed(now, dev->lastAttemptTick) < XDB401_RETRY_INTERVAL_MS) {
                return HAL_BUSY;
            }
            dev->lastAttemptTick = now;
            return _startConversion(dev);
        }

        case XDB401_RECOVERING:
            if (_i2cBusRecoveryStep(dev)) {
                uint32_t done = HAL_GetTick();

                /* Данные до сбоя могли быть искажены - сбрасываем фильтр
                   и принимаем первое новое чтение без проверки на скачок.
                   lastRawPressure НЕ сбрасываем: нужно видеть, изменился ли
                   реально отсчёт после восстановления. */
                dev->historyIndex      = 0;
                dev->historyCount      = 0;
                dev->implausibleStreak = XDB401_PLAUSIBILITY_OVERRIDE;

                /* Оставляем ошибки на пороге FAIL: пока не будет успешного
                   чтения, IsDataValid() остаётся false. */
                dev->consecutiveFailures = XDB401_FAIL_THRESHOLD;
                dev->lastAttemptTick     = done;
                dev->lastRecoveryTick    = done;
                if (dev->recoveryCount < 255) dev->recoveryCount++;

                uint32_t next = dev->recoveryBackoffMs * 2u;
                if (next > XDB401_RECOVERY_BACKOFF_MAX_MS) {
                    next = XDB401_RECOVERY_BACKOFF_MAX_MS;
                }
                dev->recoveryBackoffMs = next;

                if (dev->health == XDB401_HEALTH_RECOVERING) {
                    dev->health = XDB401_HEALTH_FAULT;
                }
                dev->state = XDB401_IDLE;
            }
            return HAL_BUSY;

        case XDB401_WAITING_CONVERSION: {
            uint32_t elapsed = HAL_GetTick() - dev->convStartTick;
            if (elapsed < XDB401_CONVERSION_MS) {
                return HAL_BUSY;
            }

            uint8_t status = 0;
            HAL_StatusTypeDef st = _readStatus(dev, &status);
            if (st != HAL_OK) {
                dev->state = XDB401_IDLE;
                _countFailure(dev);
                return st;
            }

            /* bit 3 == 1 means the sensor is still measuring */
            if ((status & 0x08u) == 0) {
                return _finishConversion(dev);
            }

            if (elapsed >= 100u) {
                dev->state = XDB401_IDLE;
                _countFailure(dev);
                return HAL_ERROR;
            }

            dev->readyCheckTick = HAL_GetTick();
            dev->readyChecks = 1;
            dev->state = XDB401_WAITING_READY;
            return HAL_BUSY;
        }

        case XDB401_WAITING_READY: {
            uint32_t now2 = HAL_GetTick();
            if ((now2 - dev->readyCheckTick) < 20u) {
                return HAL_BUSY;
            }
            if ((now2 - dev->convStartTick) >= 100u) {
                dev->state = XDB401_IDLE;
                _countFailure(dev);
                return HAL_ERROR;
            }

            uint8_t status = 0;
            HAL_StatusTypeDef st = _readStatus(dev, &status);
            if (st != HAL_OK) {
                dev->state = XDB401_IDLE;
                _countFailure(dev);
                return st;
            }

            if ((status & 0x08u) == 0) {
                return _finishConversion(dev);
            }

            dev->readyCheckTick = now2;
            if (dev->readyChecks < 255u) dev->readyChecks++;
            return HAL_BUSY;
        }

        default:
            dev->state = XDB401_IDLE;
            return HAL_ERROR;
    }
}

bool XDB401_ConsumeEvent(XDB401_Handle *dev, XDB401_Event *out) {
    if (out == NULL || dev->eventCount == 0) return false;
    *out = dev->events[dev->eventTail];
    dev->eventTail = (uint8_t)((dev->eventTail + 1u) % XDB401_EVENT_QUEUE_SIZE);
    dev->eventCount--;
    return true;
}

XDB401_Health XDB401_GetHealth(const XDB401_Handle *dev) {
    return dev->health;
}

XDB401_Reason XDB401_GetFaultReason(const XDB401_Handle *dev) {
    return dev->faultReason;
}

uint8_t XDB401_GetRecoveryCount(const XDB401_Handle *dev) {
    return dev->recoveryCount;
}

bool XDB401_IsStale(const XDB401_Handle *dev, uint32_t timeoutMs) {
    return (HAL_GetTick() - dev->lastValidReadTick) >= timeoutMs;
}

bool XDB401_IsFrozen(const XDB401_Handle *dev) {
    return dev->frozen;
}

bool XDB401_IsDataValid(const XDB401_Handle *dev) {
    if (!dev->hasValidReading) return false;
    if (dev->health != XDB401_HEALTH_OK &&
        dev->health != XDB401_HEALTH_SUSPECT) return false;
    if (dev->frozen) return false;
    if (dev->consecutiveFailures >= XDB401_FAIL_THRESHOLD) return false;
    if ((HAL_GetTick() - dev->lastValidReadTick) >= XDB401_VALID_TIMEOUT_MS) return false;
    return true;
}
