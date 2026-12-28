#include "main.h"
#include "xdb401.h"
#include "relay_control.h"
#include "button.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "settings.h"
#include "current_sensor.h"
#include "mains.h"
#include "uart.h"
#include "protocol.h"
#include "speaker.h"
//#include "error_store.h"
IWDG_HandleTypeDef hiwdg;

#define BTN_LONGPRESS_MS   3000u
#define BTN_RESET_HOLD_MS  7000u
#define OVERCURRENT_DEBOUNCE_MS   3000u
#define LOWCURRENT_DEBOUNCE_MS    3000u
#define STICKING_SETTLE_MS   400u
#define STARTUP_SETTLE_MS   2000u

#define CURRENT_PUMP_STICKING 1.5f
#define CURRENT_WATERING_STICKING 1.5f

_Static_assert((int)XDB401_EVT_FAULT       == (int)PROTO_SENSOR_EVT_FAULT, "sensor event fault");
_Static_assert((int)XDB401_EVT_RECOVERED   == (int)PROTO_SENSOR_EVT_RECOVERED, "sensor event recovered");
_Static_assert((int)XDB401_EVT_FROZEN_WARN == (int)PROTO_SENSOR_EVT_FROZEN_WARN, "sensor event frozen");
_Static_assert((int)XDB401_EVT_STILL_FAULT == (int)PROTO_SENSOR_EVT_STILL_FAULT, "sensor event still");
_Static_assert((int)XDB401_EVT_RECOVERING  == (int)PROTO_SENSOR_EVT_RECOVERING, "sensor event recovering");
_Static_assert((int)XDB401_REASON_I2C        == (int)PROTO_SENSOR_REASON_I2C, "sensor reason i2c");
_Static_assert((int)XDB401_REASON_STALE      == (int)PROTO_SENSOR_REASON_STALE, "sensor reason stale");
_Static_assert((int)XDB401_REASON_FROZEN     == (int)PROTO_SENSOR_REASON_FROZEN, "sensor reason frozen");
_Static_assert((int)XDB401_REASON_IMPLAUSIBLE== (int)PROTO_SENSOR_REASON_IMPLAUSIBLE, "sensor reason impl");

float currentPump = 0.0f;
float currentWatering = 0.0f;
float lastPressureBar = 0.0f;
float lastPressureBarPoll = 0.0f;
float lastTempC = 0.0f;

static uint32_t s_pumpOverTick          = 0;
static uint32_t s_pumpLowTick           = 0;
static uint32_t s_wateringOverTick      = 0;
static uint32_t s_wateringLowTick       = 0;
static uint32_t s_pumpStuckTick         = 0;
static uint32_t s_wateringStuckTick     = 0;

static bool     s_pumpWasActuallyOn     = false;
static uint32_t s_pumpOffTick           = 0;
static uint32_t s_wateringOnTick        = 0;
static bool     s_wateringWasActuallyOn = false;
static uint32_t s_wateringOffTick       = 0;
static uint32_t s_pumpOnTick            = 0;
bool wateringIsActive = false;
bool pupmIsActive = false;
volatile uint32_t systemTick            = 0;
#ifndef WATER_STANDALONE
volatile uint32_t lastTelemetrySend     = 0;
#endif
volatile uint32_t lastLedBlink          = 0;
#ifndef WATER_STANDALONE
const uint32_t TELEMETRY_INTERVAL_MS    = 200;
#endif
void MX_IWDG_Init(void);


static uint32_t s_btnPressStartMs = 0;
static bool s_resetFired    = false;

bool errorStatus = false;
#ifndef WATER_STANDALONE
static bool lockWriteFailed;
#endif
uint8_t pumpFaults = 0;
uint8_t wateringFaults = 0;

Button btnWatering2;  // PA9
Button btnWateringOutdoor;          // PA8
static uint32_t s_btnTogglePressStartMs = 0;   // время начала нажатия

I2C_HandleTypeDef hi2c1;
ADC_HandleTypeDef hadc;
TIM_HandleTypeDef htim2;
#ifndef WATER_STANDALONE
UART_HandleTypeDef huart2;
#endif
XDB401_Handle pressureSensor;
Speaker_Handle speaker;
Settings           settings;
static MainsWindow mains = { .rms10 = UINT16_MAX };
static ACS_Handle voltageAdc;
TIM_HandleTypeDef htim1;
ACS_Handle acs1;
ACS_Handle acs2;
//IWDG_HandleTypeDef hiwdg;
ButtonEvent btnEvt;

void SystemClock_Config(void);
static void MX_GPIO_Init(void);

static void MX_ADC_Init(void);
static void MX_TIM2_Init(void);
static void MX_TIM1_Speaker_Init(void);
#ifndef WATER_STANDALONE
static void MX_USART2_UART_Init(void);
#endif
static void I2C_BusReset(void);
static bool _debounce(bool conditionNow, uint32_t *sinceTick, uint32_t debounceMs);
void ledTick(void);
void calcError(void);
#ifndef WATER_STANDALONE
void telemetryTick(void);
void calcUART(void);
#endif
void buttonTick(void);
#ifndef WATER_STANDALONE
static void sendCurrentConfig(uint8_t seq);
static void buildTelemetry(ProtoTelemetry *t);
static void clearFaults(uint8_t mask);
#endif
static void handleSensorEvents(void);

int main(void)
{
    HAL_Init();

    HAL_NVIC_SetPriority(SysTick_IRQn, 0, 0);
#ifndef WATER_STANDALONE
    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
#endif
    HAL_NVIC_SetPriority(TIM2_IRQn, 1, 0);


    MX_IWDG_Init();
    SystemClock_Config();
#ifndef WATER_STANDALONE
    __HAL_RCC_USART2_CLK_ENABLE();
#endif
    MX_GPIO_Init();

    MX_I2C1_Init();
    I2C_BusReset();
    MX_ADC_Init();
    MX_TIM2_Init();
    MX_TIM1_Speaker_Init();
#ifndef WATER_STANDALONE
    MX_USART2_UART_Init();

    HAL_NVIC_SetPriority(USART2_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);

    UART_Init(&huart2);
#endif

#ifdef WATER_STANDALONE
    // Keep the original flash record intact. Only discard remote lock bits
    // in RAM when the CRC and measured limits are valid.
    if (Settings_Load(&settings) == HAL_OK) settings.locks = 0;
#else
    if (Settings_Load(&settings) != HAL_OK) Settings_Save(&settings);
#endif

    /*
    uint32_t storedError = 0;
	ErrorStore_Load(&storedError);
	errorState  = (uint8_t)storedError;
	errorStatus = (errorState != 0);
	s_wasErrorFree = !errorStatus;
	*/

    ACS_Init(&voltageAdc, &hadc, ADC_CHANNEL_4);
    ACS_Init(&acs1, &hadc, ADC_CHANNEL_8);
    ACS_Init(&acs2, &hadc, ADC_CHANNEL_9);

    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_4 | GPIO_PIN_5, GPIO_PIN_RESET);
    HAL_Delay(200);

    ACS_CalibrateZero(&acs1, 200);
    HAL_IWDG_Refresh(&hiwdg);
    ACS_CalibrateZero(&acs2, 200);

    Button_Init(&btnWatering2, GPIOA, GPIO_PIN_9);
    Button_Init(&btnWateringOutdoor, GPIOA, GPIO_PIN_8);
    XDB401_Init(&pressureSensor, &hi2c1);

    RelayControl_Init();
    RelayControl_SetLocks(settings.locks);
    RelayControl_SetThresholds(settings.pressureOn, settings.pressureOff);
#ifndef WATER_STANDALONE
    sendCurrentConfig(0);
#endif

	Speaker_Init(&speaker, &htim1, TIM_CHANNEL_1);
	Speaker_BeepStartup(&speaker);
	if (errorStatus) Speaker_StartAlarm(&speaker);


    while (1) {
#ifndef WATER_STANDALONE
        UART_Poll();
#endif
        Speaker_Update(&speaker);
        ledTick();

        XDB401_SetPumpRunning(&pressureSensor, RelayControl_IsPumpActuallyOn());
        XDB401_Poll(&pressureSensor);
        ACS_Update(&acs1);
        ACS_Update(&acs2);
        uint32_t ms = HAL_GetTick();
        if (ms != mains.last) {
            uint16_t sample = ACS_ReadRaw(&voltageAdc);
            if (voltageAdc.readError) mains = (MainsWindow){ .last = ms, .rms10 = UINT16_MAX };
            else mains_sample(&mains, ms, sample);
        }

    	currentPump = ACS_GetCurrent(&acs1);
    	currentWatering = ACS_GetCurrent(&acs2);
    	pupmIsActive = RelayControl_IsPumpActive();
    	wateringIsActive = RelayControl_IsWateringActive();

#ifndef WATER_STANDALONE
        if (UART_isAvailable()) calcUART();
#endif

        buttonTick();

        lastPressureBar = pressureSensor.lastPressureBar;
        lastTempC = pressureSensor.lastTemperatureC;
        handleSensorEvents();

        if (acs1.readError || acs1.calibrationFailed) pumpFaults |= PROTO_PF_CURRENT;
        if (acs2.readError || acs2.calibrationFailed) {
            wateringFaults |= PROTO_WF_CURRENT;
            if (RelayControl_IsWateringActive()) RelayControl_WateringOff();
        }
        if (pumpFaults == 0 && XDB401_IsDataValid(&pressureSensor)) {
            RelayControl_UpdatePump(lastPressureBar);
        } else if (RelayControl_IsPumpActive()) {
            RelayControl_PumpOff();
        }


        RelayControl_Tick();

        bool pumpActuallyOn = RelayControl_IsPumpActuallyOn();
        if (s_pumpWasActuallyOn && !pumpActuallyOn) {
            s_pumpOffTick = HAL_GetTick();
        }
        if (!s_pumpWasActuallyOn && pumpActuallyOn) {
            s_pumpOnTick = HAL_GetTick();
        }
        s_pumpWasActuallyOn = pumpActuallyOn;

        bool wateringActuallyOn = RelayControl_IsWateringActuallyOn();
        if (s_wateringWasActuallyOn && !wateringActuallyOn) {
            s_wateringOffTick = HAL_GetTick();
        }
        if (!s_wateringWasActuallyOn && wateringActuallyOn) {
            s_wateringOnTick = HAL_GetTick();
        }
        s_wateringWasActuallyOn = wateringActuallyOn;

#ifndef WATER_STANDALONE
		telemetryTick();
#endif

        if (HAL_GetTick() > 1000) calcError();

        HAL_IWDG_Refresh(&hiwdg);
    }
}

void buttonTick(void) {
    // ---- Обработка кнопки PA9 ----
    btnEvt = Button_Update(&btnWatering2);

    if (btnEvt == BTN_EVENT_PRESS) {
        s_btnPressStartMs = HAL_GetTick();
        s_resetFired      = false;
    }

    if (btnEvt == BTN_EVENT_HOLD) {
        uint32_t heldMs = HAL_GetTick() - s_btnPressStartMs;
        if (!s_resetFired && heldMs >= BTN_RESET_HOLD_MS) {
            s_resetFired = true;
            NVIC_SystemReset();
        }
    }

    if (btnEvt == BTN_EVENT_RELEASE) {
        uint32_t heldMs = HAL_GetTick() - s_btnPressStartMs;
        if (heldMs >= BTN_RESET_HOLD_MS) {
            // ничего не делаем (перезагрузка уже произошла)
        }
        else if (heldMs >= BTN_LONGPRESS_MS) {
            if (wateringFaults == 0 && !(settings.locks & (LOCK_STATION | LOCK_WATER))) {
                RelayControl_SetWateringPriority(true);
                RelayControl_WateringOn();
            }
        }
        else {
            if (RelayControl_IsWateringActive()) {
                RelayControl_WateringOff();
                RelayControl_ResetPriority();
                Speaker_BeepStartup(&speaker);
            } else if (wateringFaults == 0 && !(settings.locks & (LOCK_STATION | LOCK_WATER))) {
                RelayControl_ResetPriority();
                RelayControl_WateringOn();
                Speaker_BeepStartup(&speaker);
            }
        }
        s_resetFired = false;
    }

    // ---- Обработка кнопки PA8 ----
    ButtonEvent evtToggle = Button_Update(&btnWateringOutdoor);

    if (evtToggle == BTN_EVENT_PRESS) {
        s_btnTogglePressStartMs = HAL_GetTick();
    }

    if (evtToggle == BTN_EVENT_RELEASE) {
        uint32_t heldMs = HAL_GetTick() - s_btnTogglePressStartMs;
        if (heldMs < BTN_LONGPRESS_MS) {   // короткое нажатие (< 3 с)
            if (RelayControl_IsWateringActive()) {
                RelayControl_WateringOff();
            } else if (wateringFaults == 0 && !(settings.locks & (LOCK_STATION | LOCK_WATER))) {
                RelayControl_WateringOn();
            }
            Speaker_BeepStartup(&speaker);
        }

    }

}

#ifndef WATER_STANDALONE
static int16_t clamp_current_ma(float amps)
{
    if (amps > 32.767f) amps = 32.767f;
    if (amps < -32.768f) amps = -32.768f;
    return (int16_t)(amps * 1000.0f + (amps >= 0.0f ? 0.5f : -0.5f));
}

static int16_t clamp_temp_cc(float celsius)
{
    if (celsius > 327.67f) celsius = 327.67f;
    if (celsius < -327.68f) celsius = -327.68f;
    return (int16_t)(celsius * 100.0f + (celsius >= 0.0f ? 0.5f : -0.5f));
}

static void sendCurrentConfig(uint8_t seq)
{
    ProtoConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 2;
    cfg.vmin = settings.vmin;
    cfg.vmax = settings.vmax;
    cfg.vgain = settings.vgain;
    cfg.pressure_on_cbar  = (uint16_t)(settings.pressureOn * 100.0f + 0.5f);
    cfg.pressure_off_cbar = (uint16_t)(settings.pressureOff * 100.0f + 0.5f);
    cfg.pump_max_time_s   = settings.pumpMaxTimeSession;
    cfg.pump_current_min_ca     = (uint16_t)(settings.pumpCurrentMin * 100.0f + 0.5f);
    cfg.pump_current_max_ca     = (uint16_t)(settings.pumpCurrentMax * 100.0f + 0.5f);
    cfg.watering_current_min_ca = (uint16_t)(settings.wateringCurrentMin * 100.0f + 0.5f);
    cfg.watering_current_max_ca = (uint16_t)(settings.wateringCurrentMax * 100.0f + 0.5f);
    UART_sendConfig(&cfg, seq);
}

static void buildTelemetry(ProtoTelemetry *t)
{
    memset(t, 0, sizeof(*t));

    float p = lastPressureBar;
    if (p < 0.0f) p = 0.0f;
    if (p > 655.35f) p = 655.35f;

    t->pressure_cbar       = (uint16_t)(p * 100.0f + 0.5f);
    t->pump_current_ma     = clamp_current_ma(currentPump);
    t->watering_current_ma = clamp_current_ma(currentWatering);
    t->temperature_cc      = clamp_temp_cc(lastTempC);
    t->pump_faults         = pumpFaults;
    t->watering_faults     = wateringFaults;
    t->pump_mode           = (uint8_t)RelayControl_GetPumpMode();
    t->priority = (lockWriteFailed ? 0u : LOCK_SET) |
                  (settings.locks << 1) | RelayControl_GetPriority();

    uint8_t flags = 0;
    if (RelayControl_IsPumpActuallyOn())     flags |= PROTO_FLAG_PUMP_ACTUAL;
    if (RelayControl_IsWateringActuallyOn()) flags |= PROTO_FLAG_WATER_ACTUAL;
    if (RelayControl_IsPumpActive())         flags |= PROTO_FLAG_PUMP_REQUESTED;
    if (RelayControl_IsWateringActive())     flags |= PROTO_FLAG_WATER_REQUESTED;
    if (XDB401_IsDataValid(&pressureSensor)) flags |= PROTO_FLAG_PRESSURE_VALID;
    if (pressureSensor.tempValid &&
        HAL_GetTick() - pressureSensor.lastTempReadTick < XDB401_VALID_TIMEOUT_MS)
        flags |= PROTO_FLAG_TEMP_VALID;
    if (pressureSensor.frozenWarned) flags |= PROTO_FLAG_PRESSURE_STATIC;
    if (btnEvt == BTN_EVENT_HOLD)            flags |= PROTO_FLAG_BUTTON_HOLD;
    t->flags = flags;

    t->tick_ms = HAL_GetTick();
    t->adc_rms_x10 = mains.rms10;
    uint16_t dv;
    t->mains_status = mains_state(mains.rms10, settings.vgain, settings.vmin, settings.vmax, &dv);
    t->mains_dv = dv;
}

static void clearFaults(uint8_t mask)
{
    bool clear_pump  = (mask & 0x01u) != 0;
    bool clear_water = (mask & 0x02u) != 0;

    if (mask == 0xFFu) {
        clear_pump = true;
        clear_water = true;
    }

    if (clear_pump) {
        pumpFaults = 0;
        RelayControl_PumpOff();
        RelayControl_SetPumpMode(RELAY_PUMP_MODE_WAIT_LOW, lastPressureBar);
    }

    if (clear_water) {
        wateringFaults = 0;
        RelayControl_WateringOff();
    }

    s_pumpOverTick = s_pumpLowTick = 0;
    s_wateringOverTick = s_wateringLowTick = 0;
    s_pumpStuckTick = s_wateringStuckTick = 0;

    errorStatus = (pumpFaults != 0) || (wateringFaults != 0);
    if (!errorStatus) {
        Speaker_Stop(&speaker);
    }
}
#endif

static void handleSensorEvents(void)
{
    XDB401_Event ev;

    while (XDB401_ConsumeEvent(&pressureSensor, &ev)) {
#ifndef WATER_STANDALONE
        ProtoSensorEvent out;
        memset(&out, 0, sizeof(out));
        out.event          = (uint8_t)ev.type;
        out.reason         = (uint8_t)ev.reason;
        out.flags          = ev.flags;
        out.recovery_count = ev.recoveryCount;
        out.pressure_cbar  = ev.pressureCbar;
        out.duration_s     = ev.durationS;
        out.raw_pressure   = ev.rawPressure;
        UART_sendSensorEvent(&out);
#endif

        if (ev.type == XDB401_EVT_FAULT) {
            pumpFaults |= PROTO_PF_PRESSURE;
            RelayControl_PressureFault();
            errorStatus = (pumpFaults != 0) || (wateringFaults != 0);
        } else if (ev.type == XDB401_EVT_RECOVERED) {
            /* Автоматически снимаем только аварию датчика давления.
               Остальные аварии (ток, таймаут, залипание) остаются. */
            pumpFaults &= (uint8_t)~PROTO_PF_PRESSURE;
            errorStatus = (pumpFaults != 0) || (wateringFaults != 0);

            // The main loop re-evaluates AUTO only with valid pressure.
            if (!errorStatus) {
                Speaker_Stop(&speaker);
            }
        }
    }
}

#ifndef WATER_STANDALONE
void calcUART(void)
{
    UART_Command cmd;

    while (UART_read(&cmd)) {
        switch (cmd.type) {

        case UART_CMD_GET_CONFIG:
            sendCurrentConfig(cmd.seq);
            break;

        case UART_CMD_SET_CONFIG: {
            Settings tmp = settings;
            tmp.magic = SETTINGS_MAGIC;
            tmp.pressureOn  = (float)cmd.config.pressure_on_cbar / 100.0f;
            tmp.pressureOff = (float)cmd.config.pressure_off_cbar / 100.0f;
            tmp.pumpMaxTimeSession = cmd.config.pump_max_time_s;
            tmp.pumpCurrentMin = (float)cmd.config.pump_current_min_ca / 100.0f;
            tmp.pumpCurrentMax = (float)cmd.config.pump_current_max_ca / 100.0f;
            tmp.wateringCurrentMin = (float)cmd.config.watering_current_min_ca / 100.0f;
            tmp.wateringCurrentMax = (float)cmd.config.watering_current_max_ca / 100.0f;

            tmp.vmin = cmd.config.vmin;
            tmp.vmax = cmd.config.vmax;
            tmp.vgain = cmd.config.vgain;
            if (cmd.config.version != 2 || !Settings_ValuesValid(&tmp)) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_CONFIG, PROTO_ACK_BAD_VALUE);
                break;
            }

            if (Settings_Save(&tmp) != HAL_OK) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_CONFIG, PROTO_ACK_INTERNAL);
                break;
            }

            settings = tmp;
            lockWriteFailed = false;
            RelayControl_SetThresholds(settings.pressureOn, settings.pressureOff);
            UART_sendAck(cmd.seq, PROTO_CMD_SET_CONFIG, PROTO_ACK_OK);
            sendCurrentConfig(cmd.seq);
            Speaker_BeepStartup(&speaker);
            break;
        }

        case UART_CMD_SET_PUMP_MODE:
            if (cmd.pump_mode > PROTO_PUMP_MODE_DISABLED) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_PUMP_MODE, PROTO_ACK_BAD_VALUE);
            } else if (((settings.locks & (LOCK_STATION | LOCK_PUMP)) || pumpFaults != 0 || !XDB401_IsDataValid(&pressureSensor)) && cmd.pump_mode != PROTO_PUMP_MODE_DISABLED) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_PUMP_MODE, PROTO_ACK_BUSY);
            } else {
                RelayControl_SetPumpMode((RelayPumpMode)cmd.pump_mode, lastPressureBar);
                UART_sendAck(cmd.seq, PROTO_CMD_SET_PUMP_MODE, PROTO_ACK_OK);
            }
            break;

        case UART_CMD_SET_WATERING:
            if (cmd.watering_on > 1u) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_WATERING, PROTO_ACK_BAD_VALUE);
            } else if (cmd.watering_on && (wateringFaults || (settings.locks & (LOCK_STATION | LOCK_WATER)))) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_WATERING, PROTO_ACK_BUSY);
            } else {
                if (cmd.watering_on) RelayControl_WateringOn();
                else                 RelayControl_WateringOff();
                UART_sendAck(cmd.seq, PROTO_CMD_SET_WATERING, PROTO_ACK_OK);
            }
            break;

        case UART_CMD_SET_LOCK: {
            uint8_t bit = cmd.lock & ~LOCK_SET;
            if (bit != LOCK_STATION && bit != LOCK_PUMP && bit != LOCK_WATER) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_LOCK, PROTO_ACK_BAD_VALUE);
                break;
            }
            Settings next = settings;
            if (cmd.lock & LOCK_SET) {
                next.locks |= bit;
                RelayControl_SetLocks(next.locks);
            } else {
                next.locks &= ~bit;
            }
            if (Settings_Save(&next) != HAL_OK) {
                // Keep all outputs inhibited after a failed flash transaction.
                lockWriteFailed = true;
                settings.locks = LOCK_ALL;
                RelayControl_SetLocks(settings.locks);
                UART_sendAck(cmd.seq, PROTO_CMD_SET_LOCK, PROTO_ACK_INTERNAL);
                break;
            }
            lockWriteFailed = false;
            settings.locks = next.locks;
            RelayControl_SetLocks(settings.locks);
            UART_sendAck(cmd.seq, PROTO_CMD_SET_LOCK, PROTO_ACK_OK);
            break;
        }

        case UART_CMD_SET_PRIORITY:
            if (cmd.priority > 1u) {
                UART_sendAck(cmd.seq, PROTO_CMD_SET_PRIORITY, PROTO_ACK_BAD_VALUE);
            } else {
                RelayControl_SetPriority(cmd.priority == 1u
                                         ? RELAY_PRIORITY_WATERING
                                         : RELAY_PRIORITY_PUMP);
                UART_sendAck(cmd.seq, PROTO_CMD_SET_PRIORITY, PROTO_ACK_OK);
            }
            break;

        case UART_CMD_CLEAR_FAULTS:
            clearFaults(cmd.clear_mask);
            UART_sendAck(cmd.seq, PROTO_CMD_CLEAR_FAULTS, PROTO_ACK_OK);
            break;

        case UART_CMD_GET_STATE: {
            ProtoTelemetry t;
            buildTelemetry(&t);
            UART_sendTelemetry(&t, cmd.seq);
            break;
        }

        default:
            break;
        }
    }
}

void telemetryTick(void)
{
    uint32_t now = HAL_GetTick();
    if ((now - lastTelemetrySend) < TELEMETRY_INTERVAL_MS) return;
    lastTelemetrySend = now;

    ProtoTelemetry t;
    buildTelemetry(&t);
    UART_sendTelemetry(&t, 0);
}
#endif

void ledTick(void)
{
    uint32_t now = HAL_GetTick();
    if (errorStatus) {
        if ((now - lastLedBlink) >= 300) {
            lastLedBlink = now;
            HAL_GPIO_WritePin(
                    GPIOB,
                    GPIO_PIN_3,
                    HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_3) ? GPIO_PIN_RESET : GPIO_PIN_SET);
        }
        return;
    }

    if (wateringIsActive || pupmIsActive) HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, GPIO_PIN_SET);
    else HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, GPIO_PIN_RESET);
}

void calcError(void)
{
    uint8_t live_pump = 0;
    uint8_t live_water = 0;
    uint32_t now = HAL_GetTick();

    if (pupmIsActive &&
        RelayControl_GetPumpSessionSeconds() > settings.pumpMaxTimeSession) {
        live_pump |= PROTO_PF_TIMEOUT;
    }

    bool pumpOverNow = pupmIsActive && (currentPump > settings.pumpCurrentMax);
    if (_debounce(pumpOverNow, &s_pumpOverTick, OVERCURRENT_DEBOUNCE_MS)) {
        live_pump |= PROTO_PF_CURRENT;
    }

    bool pumpLowNow = pupmIsActive
                   && RelayControl_IsPumpActuallyOn()
                   && ((now - s_pumpOnTick) > STARTUP_SETTLE_MS)
                   && (currentPump < settings.pumpCurrentMin);
    if (_debounce(pumpLowNow, &s_pumpLowTick, LOWCURRENT_DEBOUNCE_MS)) {
        live_pump |= PROTO_PF_CURRENT;
    }

    bool wateringLowNow = wateringIsActive
                       && RelayControl_IsWateringActuallyOn()
                       && ((now - s_wateringOnTick) > STARTUP_SETTLE_MS)
                       && (currentWatering < settings.wateringCurrentMin);
    if (_debounce(wateringLowNow, &s_wateringLowTick, LOWCURRENT_DEBOUNCE_MS)) {
        live_water |= PROTO_WF_CURRENT;
    }

    bool wateringOverNow = wateringIsActive &&
                           (currentWatering > settings.wateringCurrentMax);
    if (_debounce(wateringOverNow, &s_wateringOverTick, OVERCURRENT_DEBOUNCE_MS)) {
        live_water |= PROTO_WF_CURRENT;
    }

    // The driver latches confirmed faults via handleSensorEvents().
    // The main loop inhibits pumping even before the first valid sample.
    bool pumpJustTurnedOff = (now - s_pumpOffTick) < STICKING_SETTLE_MS;
    bool pumpStuckNow = !pupmIsActive && !pumpJustTurnedOff &&
                        (currentPump > CURRENT_PUMP_STICKING);
    if (_debounce(pumpStuckNow, &s_pumpStuckTick, 1000u)) {
        live_pump |= PROTO_PF_STICKING;
    }

    bool wateringJustTurnedOff = (now - s_wateringOffTick) < STICKING_SETTLE_MS;
    bool wateringStuckNow = !wateringIsActive && !wateringJustTurnedOff &&
                            (currentWatering > CURRENT_WATERING_STICKING);
    if (_debounce(wateringStuckNow, &s_wateringStuckTick, 1000u)) {
        live_water |= PROTO_WF_STICKING;
    }

    pumpFaults |= live_pump;
    wateringFaults |= live_water;
    errorStatus = (pumpFaults != 0) || (wateringFaults != 0);

    if (wateringFaults != 0 && RelayControl_IsWateringActive()) {
        RelayControl_WateringOff();
    }
    if (pumpFaults != 0 && RelayControl_IsPumpActive()) {
        RelayControl_PumpOff();
    }

    if (errorStatus) {
        Speaker_StartAlarm(&speaker);
    } else {
        Speaker_Stop(&speaker);
    }
}

void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
    RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

    RCC_OscInitStruct.OscillatorType        = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_HSI14;
    RCC_OscInitStruct.HSIState              = RCC_HSI_ON;
    RCC_OscInitStruct.HSI14State            = RCC_HSI14_ON;
    RCC_OscInitStruct.HSICalibrationValue   = RCC_HSICALIBRATION_DEFAULT;
    RCC_OscInitStruct.HSI14CalibrationValue = 16;
    RCC_OscInitStruct.PLL.PLLState          = RCC_PLL_NONE;
    HAL_RCC_OscConfig(&RCC_OscInitStruct);

    RCC_ClkInitStruct.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1;
    RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_HSI;
    RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
    HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0);

    PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_I2C1;
    PeriphClkInit.I2c1ClockSelection   = RCC_I2C1CLKSOURCE_HSI;
    HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit);
}

static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();

    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_4 | GPIO_PIN_5, GPIO_PIN_RESET);
    GPIO_InitStruct.Pin   = GPIO_PIN_4 | GPIO_PIN_5;
    GPIO_InitStruct.Mode  = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull  = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

    GPIO_InitStruct.Pin  = GPIO_PIN_9;
    GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);


    GPIO_InitStruct.Pin       = GPIO_PIN_8;
    GPIO_InitStruct.Mode      = GPIO_MODE_INPUT;
    GPIO_InitStruct.Pull      = GPIO_PULLUP;     // подтяжка к питанию (кнопка на землю)
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);


    GPIO_InitStruct.Pin  = GPIO_PIN_0;
    GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    GPIO_InitStruct.Pin       = GPIO_PIN_6 | GPIO_PIN_7;
    GPIO_InitStruct.Mode      = GPIO_MODE_AF_OD;
    GPIO_InitStruct.Pull      = GPIO_PULLUP;
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF1_I2C1;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

    GPIO_InitStruct.Pin  = GPIO_PIN_0 | GPIO_PIN_1;
    GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

#ifndef WATER_STANDALONE
    GPIO_InitStruct.Pin       = GPIO_PIN_2;
    GPIO_InitStruct.Mode      = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull      = GPIO_PULLUP;
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF1_USART2;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
#endif

    GPIO_InitStruct.Pin   = GPIO_PIN_3;
	GPIO_InitStruct.Mode  = GPIO_MODE_OUTPUT_PP;
	GPIO_InitStruct.Pull  = GPIO_NOPULL;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
	HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
}

static void MX_ADC_Init(void)
{
    hadc.Instance                   = ADC1;
    hadc.Init.ClockPrescaler        = ADC_CLOCK_ASYNC_DIV1;
    hadc.Init.Resolution            = ADC_RESOLUTION_12B;
    hadc.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc.Init.ScanConvMode          = ADC_SCAN_DIRECTION_FORWARD;
    hadc.Init.EOCSelection          = ADC_EOC_SINGLE_CONV;
    hadc.Init.LowPowerAutoWait      = DISABLE;
    hadc.Init.LowPowerAutoPowerOff  = DISABLE;
    hadc.Init.ContinuousConvMode    = DISABLE;
    hadc.Init.DiscontinuousConvMode = DISABLE;
    hadc.Init.ExternalTrigConv      = ADC_SOFTWARE_START;
    hadc.Init.ExternalTrigConvEdge  = ADC_EXTERNALTRIGCONVEDGE_NONE;
    hadc.Init.DMAContinuousRequests = DISABLE;
    hadc.Init.Overrun               = ADC_OVR_DATA_PRESERVED;
    if (HAL_ADC_Init(&hadc) != HAL_OK ||
        HAL_ADCEx_Calibration_Start(&hadc) != HAL_OK) Error_Handler();
}

void MX_I2C1_Init(void)
{
    hi2c1.Instance              = I2C1;
    hi2c1.Init.Timing           = 0x00201D2B;
    hi2c1.Init.OwnAddress1      = 0;
    hi2c1.Init.AddressingMode   = I2C_ADDRESSINGMODE_7BIT;
    hi2c1.Init.DualAddressMode  = I2C_DUALADDRESS_DISABLE;
    hi2c1.Init.OwnAddress2      = 0;
    hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
    hi2c1.Init.GeneralCallMode  = I2C_GENERALCALL_DISABLE;
    hi2c1.Init.NoStretchMode    = I2C_NOSTRETCH_DISABLE;
    HAL_I2C_Init(&hi2c1);
    HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE);
    HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0);
}

#ifndef WATER_STANDALONE
static void MX_USART2_UART_Init(void)
{
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 19200;
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;
    huart2.Init.StopBits     = UART_STOPBITS_1;
    huart2.Init.Parity       = UART_PARITY_NONE;
    huart2.Init.Mode         = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;

    if (HAL_UART_Init(&huart2) != HAL_OK) Error_Handler();
}
#endif

static void MX_TIM2_Init(void)
{
    TIM_ClockConfigTypeDef sClockSourceConfig = {0};
    TIM_MasterConfigTypeDef sMasterConfig = {0};

    htim2.Instance = TIM2;
    htim2.Init.Prescaler = 8000 - 1;
    htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim2.Init.Period = 1000 - 1;
    htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
    HAL_TIM_Base_Init(&htim2);

    sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
    HAL_TIM_ConfigClockSource(&htim2, &sClockSourceConfig);

    sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
    sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
    HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig);

    HAL_NVIC_SetPriority(TIM2_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);

    HAL_TIM_Base_Start_IT(&htim2);
}
static void MX_TIM1_Speaker_Init(void)
{
    __HAL_RCC_TIM1_CLK_ENABLE();

    TIM_OC_InitTypeDef sConfigOC = {0};

    htim1.Instance               = TIM1;
    htim1.Init.Prescaler         = 0;
    htim1.Init.CounterMode       = TIM_COUNTERMODE_UP;
    // SystemCoreClock (HSI=8МГц, как в вашем SystemClock_Config) / 2700Гц - 1
    htim1.Init.Period            = (SystemCoreClock / 2700) - 1;
    htim1.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim1.Init.RepetitionCounter = 0;
    htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    if (HAL_TIM_PWM_Init(&htim1) != HAL_OK) Error_Handler();

    sConfigOC.OCMode       = TIM_OCMODE_PWM1;
    sConfigOC.Pulse        = htim1.Init.Period / 2; // скважность 50%
    sConfigOC.OCPolarity   = TIM_OCPOLARITY_HIGH;
    sConfigOC.OCFastMode   = TIM_OCFAST_DISABLE;
    sConfigOC.OCNPolarity  = TIM_OCNPOLARITY_HIGH;
    sConfigOC.OCIdleState  = TIM_OCIDLESTATE_RESET;
    sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
    if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_1) != HAL_OK) Error_Handler();

    /* TIM1 - advanced-control таймер, для вывода на пин обязательно
       нужно включить главный выход (Main Output Enable) */
    HAL_TIMEx_MasterConfigSynchronization(&htim1, &(TIM_MasterConfigTypeDef){
        .MasterOutputTrigger = TIM_TRGO_RESET,
        .MasterSlaveMode     = TIM_MASTERSLAVEMODE_DISABLE
    });
    __HAL_TIM_MOE_ENABLE(&htim1);
}
void Error_Handler(void)
{
    __disable_irq();
    while (1) {}
}

void TIM2_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&htim2);
}

#ifndef WATER_STANDALONE
void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}
#endif

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM2) {
        systemTick++;
    }
}

static void I2C_BusReset(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* Сначала отпускаем обе линии (ODR=1), потом переключаем в выход */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6 | GPIO_PIN_7, GPIO_PIN_SET);

    gpio.Mode  = GPIO_MODE_OUTPUT_OD;
    gpio.Pull  = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    gpio.Pin   = GPIO_PIN_6 | GPIO_PIN_7;
    HAL_GPIO_Init(GPIOB, &gpio);

    for (int i = 0; i < 9; i++) {
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
        HAL_Delay(1);
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
        HAL_Delay(1);
        if (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_7) == GPIO_PIN_SET) break;  // датчик отпустил SDA
    }

    /* STOP: SCL=0, SDA=0, SCL=1, SDA=1 */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_RESET);
    HAL_Delay(1);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
    HAL_Delay(1);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_SET);

    gpio.Mode      = GPIO_MODE_AF_OD;
    gpio.Alternate = GPIO_AF1_I2C1;
    HAL_GPIO_Init(GPIOB, &gpio);
}
static bool _debounce(bool conditionNow, uint32_t *sinceTick, uint32_t debounceMs)
{
    if (!conditionNow) {
        *sinceTick = 0;
        return false;
    }
    if (*sinceTick == 0) {
        *sinceTick = HAL_GetTick();
        return false;
    }
    return (HAL_GetTick() - *sinceTick) >= debounceMs;
}

void MX_IWDG_Init(void) {
    hiwdg.Instance       = IWDG;
    hiwdg.Init.Prescaler = IWDG_PRESCALER_64;
    hiwdg.Init.Reload    = 1249;                  // ~2 сек при LSI 40кГц
    hiwdg.Init.Window    = IWDG_WINDOW_DISABLE;    // явно отключить windowed-режим
    if (HAL_IWDG_Init(&hiwdg) != HAL_OK) {
        Error_Handler();
    }
}
