# UART protocol v2 (STM32 ↔ ESP8266)

Frame:

```text
0xAA | VER=0x02 | LEN | SEQ | CMD | PAYLOAD[LEN] | CRC8
```

- `LEN` — payload length, 0..32.
- `SEQ` — request sequence; periodic telemetry uses 0.
- `CRC8` — Dallas/Maxim, poly `0x31`, init 0, over `VER, LEN, SEQ, CMD, PAYLOAD`.
- Multi-byte fields are little-endian.

## Commands

| CMD | Name | Direction | Payload |
|---|---|---|---|
| `0x01` | TELEMETRY | STM32 → ESP | 17 bytes |
| `0x02` | EVENT | STM32 → ESP | 7 bytes |
| `0x03` | CONFIG | STM32 → ESP | 17 bytes |
| `0x10` | GET_CONFIG | ESP → STM32 | — |
| `0x11` | SET_CONFIG | ESP → STM32 | 17 bytes |
| `0x12` | SET_PUMP_MODE | ESP → STM32 | mode |
| `0x13` | SET_WATERING | ESP → STM32 | 0/1 |
| `0x14` | SET_PRIORITY | ESP → STM32 | 0/1 |
| `0x15` | CLEAR_FAULTS | ESP → STM32 | mask |
| `0x16` | GET_STATE | ESP → STM32 | — |
| `0x80` | ACK | STM32 → ESP | acked_cmd, status |

`ACK.status`: 0 — OK, 1 — bad length, 2 — bad value, 3 — busy, 4 — internal.

## Telemetry (17 bytes)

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
```

`flags`: bit0 pump actual, bit1 watering actual, bit2 pump requested,
bit3 watering requested, bit4 pressure valid, bit5 button hold.

## Config (17 bytes)

```text
version              u8
pressure_on_cbar     u16
pressure_off_cbar    u16
pump_max_time_s      u32
pump_current_min_ca  u16   // 0.01 A
pump_current_max_ca  u16
watering_current_min_ca u16
watering_current_max_ca u16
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
watering pump. `CLEAR_FAULTS` with mask `0xFF` clears both, stops both pumps,
silences the alarm and puts the pressure pump into `WAIT_LOW`.

## Priority

`SET_PRIORITY`: 0 — pump, 1 — watering. Only one pump can be physically on at
a time; the other waits.

## ESP8266 link

By default the ESP8266 is a WiFi station and a TCP client of the OpenWrt
service (`host:8082`). In STA mode it does not run a web server. On WiFi or
router/site failure it falls back to AP `Water Station` / `WaterStation`
(`192.168.4.1`) with a minimal setup/monitoring page.

TCP framing between ESP8266 and OpenWrt is newline-delimited JSON:
`hello`, `telemetry`, `config`, `history`, `log`, and `cmd`.
