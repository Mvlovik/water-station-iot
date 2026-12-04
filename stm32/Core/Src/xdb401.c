#include "xdb401.h"
#include <string.h>
#include "main.h"

#define XDB401_CONVERSION_MS 40

/* Таймаут одной I2C-операции. 3 байта на 100 кГц ~ 0.5 мс,
   100 мс было слишком много: блокировало главный цикл при зависшей шине */
#ifndef XDB401_I2C_TIMEOUT_MS
#define XDB401_I2C_TIMEOUT_MS      20u
#endif

/* Если столько мс не было ни одного валидного чтения - принудительно
   запускаем восстановление шины, даже если счётчик ошибок I2C не растёт */
#ifndef XDB401_STALE_RECOVERY_MS
#define XDB401_STALE_RECOVERY_MS   3000u
#endif

/* Сколько шагов (по I2C_RECOVERY_STEP_MS) ждём отпускания SCL (clock stretching) */
#define I2C_RECOVERY_STRETCH_STEPS 20u

#define I2C_RECOVERY_PORT   GPIOB
#define I2C_SCL_PIN         GPIO_PIN_6
#define I2C_SDA_PIN         GPIO_PIN_7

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
    dev->hi2c = hi2c;
    dev->historyIndex = 0;
    dev->historyCount = 0;
    memset(dev->pressureHistory, 0, sizeof(dev->pressureHistory));

    dev->state = XDB401_IDLE;
    dev->convStartTick = 0;
    dev->lastAttemptTick = 0;
    dev->readyCheckTick = 0;
    dev->readyChecks = 0;
    dev->consecutiveFailures = 0;
    dev->implausibleStreak = 0;
    dev->hasValidReading = false;

    dev->lastRawPressure = 0;
    dev->sameRawCount = 0;
    dev->frozen = false;

    dev->recoveryPhase = RECOVERY_PHASE_SETUP;
    dev->recoveryClockCount = 0;
    dev->recoveryStepTick = 0;
    dev->lastRecoveryTick = HAL_GetTick();
    dev->recoveryCount = 0;

    dev->lastValidReadTick = HAL_GetTick();

    dev->lastPressureBar = 0.0f;
    dev->lastTemperatureC = 0.0f;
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

    /* Если 24-битный отсчёт не меняется минуту при 25 Гц, датчик, скорее
       всего, завис и отдаёт последнюю конверсию. */
    if (dev->hasValidReading && pressureRAW == dev->lastRawPressure) {
        if (dev->sameRawCount < 0xFFFFu) dev->sameRawCount++;
    } else {
        dev->sameRawCount = 0;
    }
    dev->lastRawPressure = pressureRAW;
    dev->frozen = (dev->sameRawCount >= XDB401_FROZEN_SAMPLES);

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

    float filtered = _applyFilter(dev, pressureMPa);

    dev->lastPressureBar     = filtered * 10.0f;
    dev->consecutiveFailures = 0;
    dev->hasValidReading     = true;
    dev->lastValidReadTick   = HAL_GetTick();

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
        dev->lastTemperatureC = _convertTemperature(tempRAW);
    }

    dev->state = XDB401_IDLE;
    return HAL_OK;
}

static void _beginRecovery(XDB401_Handle *dev) {
    dev->state              = XDB401_RECOVERING;
    dev->recoveryPhase      = RECOVERY_PHASE_SETUP;
    dev->recoveryClockCount = 0;
    dev->recoveryStepTick   = HAL_GetTick();
}

HAL_StatusTypeDef XDB401_Poll(XDB401_Handle *dev) {
    switch (dev->state) {
        case XDB401_IDLE: {
            uint32_t now = HAL_GetTick();

            /* Восстановление по счётчику ошибок I2C */
            if (dev->consecutiveFailures >= XDB401_RECOVERY_THRESHOLD) {
                _beginRecovery(dev);
                return HAL_BUSY;
            }

            /* Восстановление по "залипшим" данным: транзакции формально
               идут, но валидных чтений давно нет. Не чаще раза в
               XDB401_STALE_RECOVERY_MS. */
            if ((now - dev->lastValidReadTick) >= XDB401_STALE_RECOVERY_MS &&
                (now - dev->lastRecoveryTick)  >= XDB401_STALE_RECOVERY_MS) {
                _beginRecovery(dev);
                return HAL_BUSY;
            }

            /* Замороженный 24-битный отсчёт: пробуем перезапустить шину,
               даже если I2C-транзакции формально успешны. */
            if (dev->frozen &&
                (now - dev->lastRecoveryTick) >= XDB401_STALE_RECOVERY_MS) {
                _beginRecovery(dev);
                return HAL_BUSY;
            }

            if (dev->consecutiveFailures > 0 &&
                (now - dev->lastAttemptTick) < XDB401_RETRY_INTERVAL_MS) {
                return HAL_BUSY;
            }
            dev->lastAttemptTick = now;
            return _startConversion(dev);
        }

        case XDB401_RECOVERING:
            if (_i2cBusRecoveryStep(dev)) {
                uint32_t now = HAL_GetTick();

                /* Данные до сбоя могли быть искажены - сбрасываем фильтр
                   и принимаем первое новое чтение без проверки на скачок */
                dev->historyIndex      = 0;
                dev->historyCount      = 0;
                dev->implausibleStreak = XDB401_PLAUSIBILITY_OVERRIDE;
                dev->lastRawPressure   = 0;
                dev->sameRawCount      = 0;
                dev->frozen            = false;

                /* Оставляем ошибки на пороге FAIL: пока не будет успешного
                   чтения, IsDataValid() остаётся false, а 3 новые неудачи
                   подряд снова приведут к восстановлению */
                dev->consecutiveFailures = XDB401_FAIL_THRESHOLD;
                dev->lastAttemptTick     = now;
                dev->lastRecoveryTick    = now;
                if (dev->recoveryCount < 255) dev->recoveryCount++;
                dev->state               = XDB401_IDLE;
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
            uint32_t now = HAL_GetTick();
            if ((now - dev->readyCheckTick) < 20u) {
                return HAL_BUSY;
            }
            if ((now - dev->convStartTick) >= 100u) {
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

            dev->readyCheckTick = now;
            if (dev->readyChecks < 255u) dev->readyChecks++;
            return HAL_BUSY;
        }

        default:
            dev->state = XDB401_IDLE;
            return HAL_ERROR;
    }
}

bool XDB401_IsStale(const XDB401_Handle *dev, uint32_t timeoutMs) {
    return (HAL_GetTick() - dev->lastValidReadTick) >= timeoutMs;
}

bool XDB401_IsFrozen(const XDB401_Handle *dev) {
    return dev->frozen;
}

bool XDB401_IsDataValid(const XDB401_Handle *dev) {
    if (!dev->hasValidReading) return false;
    if (dev->consecutiveFailures >= XDB401_FAIL_THRESHOLD) return false;
    if (dev->frozen) return false;
    if ((HAL_GetTick() - dev->lastValidReadTick) >= XDB401_VALID_TIMEOUT_MS) return false;
    return true;
}
