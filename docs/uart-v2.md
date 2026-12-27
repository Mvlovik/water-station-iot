# UART protocol v2 (STM32 ↔ ESP8266)

Frame:

```text
0xAA | VER=0x02 | LEN | SEQ | CMD | PAYLOAD[LEN] | CRC8
```

- `LEN` — payload length, 0..32.
- `SEQ` — request sequence; periodic telemetry uses 0.
- `CRC8` — MSB-first, poly `0x31`, init 0, over `VER, LEN, SEQ, CMD, PAYLOAD`.
- Multi-byte fields are little-endian.

## Commands

| CMD | Name | Direction | Payload |
|---|---|---|---|
| `0x01` | TELEMETRY | STM32 → ESP | 22 bytes |
| `0x02` | EVENT | STM32 → ESP | 7 bytes |
| `0x03` | CONFIG | STM32 → ESP | 23 bytes |
| `0x04` | SENSOR_EVENT | STM32 → ESP | 16 bytes |
| `0x10` | GET_CONFIG | ESP → STM32 | — |
| `0x11` | SET_CONFIG | ESP → STM32 | 23 bytes |
| `0x12` | SET_PUMP_MODE | ESP → STM32 | mode |
| `0x13` | SET_WATERING | ESP → STM32 | 0/1 |
| `0x14` | SET_PRIORITY | ESP → STM32 | 0/1 |
| `0x15` | CLEAR_FAULTS | ESP → STM32 | mask |
| `0x16` | GET_STATE | ESP → STM32 | — |
| `0x80` | ACK | STM32 → ESP | acked_cmd, status |

`ACK.status`: 0 — OK, 1 — bad length, 2 — bad value, 3 — busy, 4 — internal.

## Telemetry (22 bytes)

```text
pressure_cbar       u16   // 0.01 bar
pump_current_ma     i16
watering_current_ma i16
temperature_cc      i16   // 0.01 °C
pump_faults         u8
watering_faults     u8
pump_mode           u8
priority            u8
flags               u8
tick_ms             u32
mains_dv            u16   // 0.1 V RMS
adc_rms_x10         u16   // AC component in 0.1 ADC counts, 65535 invalid
mains_status        u8    // 0 uncalibrated, 1 normal, 2 low, 3 high, 4 invalid
```

`flags`: bit0 pump actual, bit1 watering actual, bit2 pump requested,
bit3 watering requested, bit4 pressure valid, bit5 button hold,
bit6 XDB401 temperature valid, bit7 pressure unchanged while idle (warning).
Treat pressure and temperature as independent measurements. Hide a value
when its validity bit is clear or the station is offline. Older firmware
does not set bit6 and therefore cannot confirm a fresh temperature.
Temperature comes from the pressure transducer, not a separate water probe.

## Sensor events (16 bytes)

```text
event                 u8   // 1 fault, 2 recovered, 3 frozen warning,
                           // 4 still fault heartbeat, 5 recovering
reason                u8   // 1 i2c, 2 stale, 3 frozen, 4 implausible
flags                 u8   // bit0 pressure valid, bit1 pump actual
recovery_count        u8
pressure_cbar         u16  // last known, 0.01 bar
reserved              u16
duration_s            u32  // fault age or static age
raw_pressure          u32  // last 24-bit raw value
```

STM32 sends `FAULT` when the pressure sensor becomes invalid (I2C loss,
stale data, or frozen pressure while the pump is running). The pump is
stopped and the pressure fault bit is set. Recovery attempts continue
indefinitely with backoff.

When valid readings return, STM32 waits 5 s / 10 valid samples and checks
that the data is alive. After a frozen fault, or after a fault that happened
while the pump was running, the 24-bit pressure reading must actually change;
otherwise the error is not cleared and the pump stays off. For a normal I2C
loss with the pump stopped, a stable but valid pressure is accepted. Then it
clears only the pressure fault bit, logs `RECOVERED`, and puts the pump back
into `AUTO` (unless the user had selected `DISABLED`).

A frozen pressure while the pump is **off** produces only a warning log;
it does not stop the pump. If the pump starts and the pressure still does
not change for 10 s, that becomes a fault.

## Config (23 bytes)

```text
version              u8    // 2
pressure_on_cbar     u16
pressure_off_cbar    u16
pump_max_time_s      u32
pump_current_min_ca  u16   // 0.01 A
pump_current_max_ca  u16
watering_current_min_ca u16
watering_current_max_ca u16
vmin                 u16   // volts, inclusive
vmax                 u16   // volts, inclusive
vgain                u16   // mains mV / ADC count, 0 = uncalibrated
```

`SET_CONFIG` is validated and saved to STM32 flash. `GET_CONFIG` is answered
with `CONFIG` using the same `SEQ`.

## Pump modes

| mode | Meaning |
|---|---|
| 0 | AUTO — start at `p <= pOn`, stop at `p >= pOff` |
| 1 | FILL — start now, stop at `p >= pOff`, then AUTO |
| 2 | WAIT_LOW — stop now, wait for the next `p <= pOn`, then AUTO |
| 3 | DISABLED — stop and do not auto-start |

## Faults

`pump_faults`: bit0 timeout, bit1 pressure sensor (stale/frozen), bit2 current,
bit3 sticking.

`watering_faults`: bit0 current, bit1 sticking, bit2 timeout.

A pump fault stops only the pressure pump; a watering fault stops only the
watering pump. The pressure fault bit is cleared automatically once the
sensor is confirmed healthy again (see SENSOR_EVENT above). Other faults
(timeout, current, sticking) remain latched. `CLEAR_FAULTS` with mask `0xFF`
clears everything, stops both pumps, silences the alarm and puts the pressure
pump into `WAIT_LOW`.

## Priority

`SET_PRIORITY`: 0 — pump, 1 — watering. Only one pump can be physically on at
a time; the other waits.

## ESP8266 link

ESP8266 works in STA mode only. No HTTP server or fallback AP.
The bridge initiates a TCP connection to 192.168.10.1:8082. Reserve
192.168.10.172 for its MAC. See the commissioning notes in README.md.
Telemetry adds voltage, vrms10 and vstate. Config adds vmin, vmax and vgain.
Both boards must be updated together. UART framing stays at version 2.
CRC implementation is MSB-first with polynomial 0x31 and initial value zero.

TCP framing between ESP8266 and OpenWrt is newline-delimited JSON:
`hello`, `telemetry`, `config`, `history`, `log`, and `cmd`.

## Блокировка запусков

Команда SET_LOCK (0x17) меняет один запрет. Младшие биты задают цель
(1 — оба выхода, 2 — насос ресивера, 4 — полив), бит 7 устанавливает
запрет, без него запрет снимается. Другие значения запрещены.
Команды моста: lock_station, unlock_station, lock_pump, unlock_pump,
lock_water, unlock_water. Снятие общей блокировки сохраняет частные.
Установка выключает выбранное реле сразу, в том числе в течение
первой секунды работы. После снятия насос остаётся выключенным до выбора
режима или перезапуска, полив нужно запустить заново.

В телеметрии priority сохраняет приоритет в бите 0. Бит 7 подтверждает
поддержку сохранённых блокировок, биты 1–3 передают их маску.
Изменение не увеличивает кадр. Мост публикует pr и locks отдельно.
При ошибке записи выходы блокируются, подтверждение маски не выдаётся.
Блокировки хранятся в поле прежнего резерва настроек под CRC.
При отсутствии валидной конфигурации включается общая блокировка.
Сброс аварий, кнопки, изменение порогов и смена приоритета запреты не снимают.

При аварии датчика в режиме AUTO запрос насоса снимается. После подтверждённого
восстановления измерений автоматика снова проверяет давление и аварии. Если
был выбран режим выключения или установлен запрет, запуска не будет.
