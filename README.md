# WaterPurifier

[**English**](README.md) | [简体中文](README.zh-CN.md)

**ESP8266 water-purifier controller**
Pump, drain and de-aeration sequencing with TDS / temperature monitoring, a 20×4 LCD and MQTT telemetry on a NodeMCU board.

[![ESP8266](https://img.shields.io/badge/ESP8266-Arduino-000000?logo=espressif&logoColor=white)](#6-interfaces-and-configuration)
[![Arduino IDE](https://img.shields.io/badge/Arduino_IDE-sketch-00979D?logo=arduino&logoColor=white)](#7-quick-start)
[![MQTT](https://img.shields.io/badge/MQTT-PubSubClient-660066?logo=mqtt&logoColor=white)](https://github.com/knolleary/pubsubclient)
[![Hardware](https://img.shields.io/badge/Hardware-MCP23017_%2B_20x4_LCD-1f6feb)](#10-hardware-deployment-and-security)
[![License](https://img.shields.io/badge/License-none_declared-lightgrey)](#12-citation-license-and-acknowledgements)

> **Project type**: firmware for a portable, backwash-capable water purifier; the repository also carries the CNIPA filing receipt for application 202410859099.4 ([Invention.png](Invention.png))
>
> **Author**: not recorded in the repository — no `LICENSE`, `AUTHORS` or git metadata
>
> **Hardware**: NodeMCU ESP8266 (ESP-12E) / MCP23017 I²C expander / 20×4 PCF8574 LCD / AHT10 / analogue TDS probe / pulse-output flow sensor

`firmware/WaterPurifier/` is the whole controller: a four-state machine drives two pumps, two valves and a UV lamp through an MCP23017, samples TDS, temperature, humidity and flow every second, mirrors the values on a 20×4 LCD and publishes them as JSON over MQTT. `experiments/` keeps two prototypes exercised outside the firmware — an ESP32 battery divider and a host-side fault-code model. No test suite, build script or benchmark ships with the repository.

---

## Table of contents

- [1. Background and goals](#1-background-and-goals)
- [2. Design overview](#2-design-overview)
- [3. Verified behaviour](#3-verified-behaviour)
- [4. Repository layout](#4-repository-layout)
- [5. Code structure](#5-code-structure)
- [6. Interfaces and configuration](#6-interfaces-and-configuration)
- [7. Quick start](#7-quick-start)
- [8. Reproducing and operating it](#8-reproducing-and-operating-it)
- [9. Code-documentation mapping](#9-code-documentation-mapping)
- [10. Hardware, deployment and security](#10-hardware-deployment-and-security)
- [11. Limitations and future work](#11-limitations-and-future-work)
- [12. Citation, license and acknowledgements](#12-citation-license-and-acknowledgements)

---

## 1. Background and goals

A portable purifier is started and left alone: pumping, draining of the membrane housing and air release must run to completion, while water quality and accumulated throughput stay readable remotely. The controller also has to survive a public broker, a shared I²C bus and a stop press at the wrong moment.

1. **Deterministic phases.** 300 s pumping, 120 s draining, 10 s air release, timed from `millis()` deltas rather than `delay()`, so console, buttons and MQTT keep working mid-phase.
2. **Pin budget.** Five relay channels plus a display do not fit on the ESP8266's usable GPIOs; the actuators sit behind a 16-bit MCP23017 at I²C `0x26`, which costs two pins.
3. **One latch-off fault model.** Filter rupture, stuck valve, over-temperature and humidity leak form a bitmask; the two critical bits lock the machine until a manual reset. It exists only as the host prototype `Error.c`.

## 2. Design overview

| Component | Design |
|---|---|
| MCU and runtime | ESP8266 NodeMCU, Arduino core, single-threaded `loop()`; 115200 baud console |
| Actuation | MCP23017 at I²C `0x26`; A0–A4 = motor 1, valve 1, motor 2, valve 2, UV lamp; A0–A5 as outputs |
| Cycle control | `IDLE` / `PUMP` / `WATER_DRAIN` / `AIR_RELEASE`; 300 / 120 / 10 s; main flow and force drain |
| Water quality | TDS probe on `A0` with a cubic fit; AHT10 for temperature and relative humidity |
| Flow metering | Rising-edge pulse counter on `GPIO14`, 1 s window, total accumulated and persisted |
| Local UI | 20×4 PCF8574 LCD at `0x27` with six custom RSSI glyphs; buttons on `GPIO12` / `GPIO13` / `GPIO10` |
| Networking | Non-blocking WiFi station state machine, then MQTT via `PubSubClient` at 1 Hz |
| Persistence | 1 KiB EEPROM emulation: SSID, password, magic byte, float total flow |

The state machine is the only writer of the expander during a cycle, but the console and the MQTT downlink can drive single outputs directly and bypass it (§11).

## 3. Verified behaviour

**No quantitative benchmark was run for this repository.** No throughput, accuracy, latency, power or reliability measurement exists in any file, and none is claimed here. The tables record what the code does, what the two captures in `docs/` show, and what the compiled prototype prints.

### 3.1 Phases and output levels

| State | Entered by | Duration | Next state |
|---|---|---|---|
| `STATE_IDLE` | boot, `stop`, end of a flow | — | — |
| `STATE_PUMP` | `pump` / `{"cmd":"pump"}`, button 1 | 300 s (`PUMP_DURATION`) | drain if `currentProcess == 1`, else idle |
| `STATE_WATER_DRAIN` | pump end, `wash` / `{"cmd":"wash"}`, button 2 | 120 s (`WATER_DRAIN_DURATION`) | air release |
| `STATE_AIR_RELEASE` | drain end | 10 s (`AIR_RELEASE_DURATION`) | idle, `currentProcess = 0` |

Main flow = 300 + 120 + 10 = 430 s; force drain = 120 + 10 = 130 s. Both start only in `STATE_IDLE`.

| MCP23017 output | `PUMP` | `WATER_DRAIN` | `AIR_RELEASE` | `IDLE` |
|---|---|---|---|---|
| A0 `MOTOR1_PIN` | HIGH | LOW | LOW | LOW |
| A1 `VALVE1_PIN` | LOW | HIGH | HIGH | LOW |
| A2 `MOTOR2_PIN` | HIGH | HIGH | HIGH | LOW |
| A3 `VALVE2_PIN` | LOW | HIGH | LOW | LOW |
| A4 `UV_PIN` | HIGH | LOW¹ | LOW¹ | LOW |

¹ The drain and air functions never write `UV_PIN`; A4 is LOW because `stopState()` runs before every transition. Motor 1 runs only while pumping, motor 2 in all three active phases.

### 3.2 Timing constants

| Constant / code | Value | Effect |
|---|---|---|
| `PUMP_DURATION` / `WATER_DRAIN_DURATION` / `AIR_RELEASE_DURATION` | 300000 / 120000 / 10000 ms | phase lengths |
| `elapsed > 10 * 1000` | 10 s | stop press ignored for the first 10 s **of the current phase**; `elapsed = millis() - stateStartTime`, reset by every `changeState()` |
| `scanKeys()` on `OneMillsecondTicker` | 1 ms, 10 equal samples | debounce, ~10 ms per new level |
| `OnesecondTicker.attach(1.0, ...)` | 1 s | sampling, LCD refresh, MQTT publish, flow accumulation |
| `connectTimeout` / `retryInterval` / `maxRetries` | 10000 ms / 30000 ms / 3 | WiFi attempt timeout, retry delay, attempts before `WIFI_FAIL` |

### 3.3 Sensing, metering and calibration arithmetic

```c
voltage = (adcRawValue / 4096.0) * 3.300 * 1.15;                 // TDS probe, A0
compensationCoefficient = 1.0 + 0.02 * (25.0 - 25.0);            // == 1.0
compensationVolatge     = voltage / compensationCoefficient;     // v below
tdsValue  = (133.42*v*v*v - 255.86*v*v + 857.39*v) * 0.5;        // printed as ppm
flowRate  = count * 60 * 1500 / 4100;                           // per 1 s, declared ml/min
Total_flow   = Total_flow + flowRate/60;                        // only in STATE_PUMP
Current_flow = Current_flow + flowRate/60;
EEPROM.put(FLOW_ADDR, Total_flow);                              // commit happens in stopState()
```

- The cubic × 0.5 is exactly the curve in [docs/tds-curve.png](docs/tds-curve.png), `y = 66.71x³ − 127.93x² + 428.7x`, R² = 1 (133.42/2, 255.86/2, 857.39/2).
- The flow capture in [docs/mqtt-payload.png](docs/mqtt-payload.png) matches `flowRate / 60`: 1470 → +24.5 between frames one second apart (Total 4312 → 4336.5).
- The voltage is divided by 4096 (12-bit full scale) on a 10-bit ADC, so the computed value is about a quarter of the pin voltage; compensation is 1.0 by construction.

![Standard TDS curve: voltage on the x-axis, NTU on the y-axis](docs/tds-curve.png)

### 3.4 Telemetry frame and display

The uplink is one JSON line built by string concatenation, published every second while WiFi and MQTT are up. Field values are the ones in the capture.

| JSON field | Source | Unit shown |
|---|---|---|
| `temp` | `m_temperature.temperature` | °C |
| `hum` | `m_humidity.relative_humidity` | % rH |
| `tds` | `tdsValue` | ppm |
| `flowRate` | `flowRate` | "ml/s" in the log, `ml/min` in the declaration |
| `Total` / `Current` | `Total_flow` / `Current_flow` | raw; the LCD shows each divided by 1000 |

LCD row 0: `flowRate`, seconds elapsed in the current phase, RSSI glyph at column 19. Row 1: total and current flow divided by 1000. Row 2: temperature and humidity. Row 3: `tdsValue`. The glyph comes from `WiFi.RSSI()` — `> -50` 5 bars, `> -60` 4, `> -70` 3, `> -80` 2, `> -90` 1, no branch below −90, glyph 0 when WiFi is down.

![Two uplink frames captured one second apart](docs/mqtt-payload.png)

### 3.5 Fault-code prototype

`experiments/fault-protection/Error.c` is a host program; the firmware contains no fault code, no latch and no call into this logic.

| Bit | Macro | Condition as coded | Severity |
|---|---|---|---|
| `0x01` | `ERR_FLOW_ABNORMAL` | `flow_ratio < 0.1` and not valve-stuck-closed | fault |
| `0x02` | `ERR_TDS_TURBID_HIGH` | `tds_turbid > 1.3 * tds_base` | fault |
| `0x04` | `ERR_TEMP_OVER` | `temp > 50.0` | fault |
| `0x08` | `ERR_HUMID_LEAK` | `humidity > 75.0` | fault |
| `0x10` | — | unused | — |
| `0x20` | `ERR_VALVE_STUCK` | should be open and `flow_ratio < 0.05`, or closed and `flow_ratio > 0.1` | critical, latches |
| `0x40` | `ERR_FILTER_BROKEN` | `flow_ratio > 1.5` and `tds_turbid > 1.8 * tds_base` | critical, latches |

The demo `main()` feeds `flow_ratio = 1.8`, `tds_turbid = 200`, `tds_base = 100`, `temp = 25`, `humidity = 60`, valve open. That sets `0x40` (flow and TDS both high) and `0x02` (TDS above 1.3×), so it prints `系统已锁机保护！故障码：0x42` and returns `SYSTEM_LOCKED`; `gcc -std=c11 -Wall -Wextra` emits no warnings. `FLOW_NORM_MIN` (0.7) is declared but never referenced.

## 4. Repository layout

```
WaterPurifier/
├── README.md                       English (this file)
├── README.zh-CN.md                 Chinese
├── .gitignore                      config.h, macOS/editor files, build artefacts
├── Invention.png                   CNIPA filing receipt, application 202410859099.4
├── docs/
│   ├── tds-curve.png               Standard TDS curve, x = voltage, y = NTU (R² = 1)
│   └── mqtt-payload.png            Two uplink frames captured on the data topic
├── firmware/WaterPurifier/         Arduino sketch directory (name must match the .ino)
│   ├── WaterPurifier.ino           State machine, sensing, LCD, keys, WiFi, MQTT, console
│   ├── config.h.example            WiFi credential template
│   ├── MCP23017.h                  Expander class and register map
│   ├── MCP23017.cpp                Register-level I²C driver
│   └── config.h                    ← local only, from the template, git-ignored, absent here
└── experiments/
    ├── battery-voltage/Battery.c   ESP32 12 V divider prototype (ADC34, 100k / 30k)
    └── fault-protection/Error.c    Fault bitmask and latch model, host build with main()
```

> `config.h` is deliberately absent: the sketch `#include`s it, so it must be created before the first build (§7). The sketch directory name must stay `WaterPurifier` for the IDE to open the `.ino`.

## 5. Code structure

### 5.1 Layers

| Layer | Files | Responsibility |
|---|---|---|
| **Actuator driver** | `MCP23017.h`, `MCP23017.cpp` | `begin(0..7)` sets the I²C offset; `pinMode` / `digitalWrite` / `digitalRead`, bulk GPIOAB access, interrupt setup (unused) |
| **Cycle control** | `WaterPurifier.ino` — `changeState()`, `startMainProcess()`, `startForceDrain()`, `loop()` | phase timing, two flows, 10 s stop guard, button events |
| **Sensing** | `WaterPurifier.ino` — `OnesecondTimer()`, `pulseCounter()`, `publishSensorData()` | TDS conversion, AHT10 read, pulse accumulation, 1 Hz frame |
| **Local UI** | `WaterPurifier.ino` — LCD block in `setup()`, `scanKeys()` | 20×4 layout, six glyphs, 1 ms debounce scan |
| **Networking** | `WaterPurifier.ino` — `WiFiTask`, `reconnect()`, `callback()` | station state machine, MQTT connect/publish/subscribe, command dispatch |
| **Persistence** | `WaterPurifier.ino` — `EEPROM.*`, `processCommand()` | credential and total-flow layout, `clear`, `save wifi` |

### 5.2 Data flow

```mermaid
flowchart LR
    TDS[TDS probe A0] --> TICK[1 s tick]
    AHT[AHT10 0x38] --> TICK
    FLOW[Flow pulses GPIO14] --> TICK
    TICK --> UI[LCD 0x27]
    TICK --> EEP[(EEPROM 1 KiB)]
    TICK --> MQ[PubSubClient]
    KEY[Buttons] --> SM[State machine]
    CMD[Command parser] --> SM
    CMD --> MCP[MCP23017 0x26]
    SM --> MCP
    MCP --> RELAY[Motor / valve / UV]
    EEP --> WIFI[WiFiTask]
    WIFI --> MQ
    MQ --> CMD
```

### 5.3 Core modules

| File | Description |
|---|---|
| `WaterPurifier.ino` | The whole application, 838 lines: `WiFiTask` (five states, 10 s timeout, 30 s retry, 3 attempts), `Button` debounce structs, four state functions, the 1 s callback, LCD rendering with six `createChar` glyphs, the `cmd` dispatch chain, the console parser, `loop()` |
| `MCP23017.h` | Class declaration, A/B register map (`IODIR`, `IPOL`, `GPINTEN`, `DEFVAL`, `INTCON`, `IOCON`, `GPPU`, `INTF`, `INTCAP`, `GPIO`, `OLAT`), `MCP23017_ADDRESS 0x20` |
| `MCP23017.cpp` | One register per call; `digitalWrite()` reads OLAT, flips one bit, writes GPIO; `begin(addr)` clamps to 0–7 and sets both ports to input |
| `config.h.example` | Five lines: `#pragma once` and the two `WIFI_*` macros with placeholder values |
| `Battery.c` | ESP32 prototype: `R1 = 100000`, `R2 = 30000`, `ADC_PIN = 34`, one `analogRead` every 500 ms |
| `Error.c` | Host prototype: threshold macros, `check_device_fault()`, sticky `g_system_locked`, `system_reset_lock()`, demo `main()` printing `0x42` |

## 6. Interfaces and configuration

### 6.1 Pin and bus map

| Signal | Pin / address | Configuration |
|---|---|---|
| TDS probe | `A0` (`TdsSensorPin`) | `INPUT`, `analogRead` once per second |
| Flow sensor | `GPIO14` (`FLOW_SENSOR_PIN`) | `INPUT`, `attachInterrupt(..., RISING)` |
| Buttons 1 / 2 / 3 | `GPIO12` / `GPIO13` / `GPIO10` | `INPUT_PULLUP`, pressed = LOW |
| LCD | I²C `0x27` | `LiquidCrystal_PCF8574 lcd(0x27)`, `begin(20, 4)`, backlight 127 |
| AHT10 | I²C `0x38` | `Adafruit_AHTX0 aht`, `aht.begin()` at the library default address |
| MCP23017 | I²C `0x26` | `mcp.begin(6)` → `0x20 \| 6`; straps A2 A1 A0 = 110 |
| Console | USB serial | 115200 baud |

Outputs are `MOTOR1_PIN` (0), `VALVE1_PIN` (1), `MOTOR2_PIN` (2), `VALVE2_PIN` (3), `UV_PIN` (4); levels per state are in §3.1. Every write is a read-modify-write of one register, so changing one relay re-reads the whole port.

### 6.2 EEPROM map

| Offset | Bytes | Content | Written by |
|---|---|---|---|
| `0` | up to 64 | SSID, NUL-terminated (`SSID_ADDR`) | `save wifi` |
| `64` | up to 960 | password, NUL-terminated (`PASS_ADDR`) | `save wifi` |
| `128` | 4 | `Total_flow` as `float` (`FLOW_ADDR`) | 1 s tick while pumping; `clear` |
| `1023` | 1 | magic byte `0xAA` (`MAGIC_NUM`) | `save wifi` |

The password is read from 64 to 1022, so a password of 64 characters or more runs into the float at 128; the SSID is not length-checked against its 64-byte slot either.

### 6.3 MQTT interface

```text
broker    broker-cn.emqx.io:1883     plain TCP, no credentials, no TLS
uplink    dongda/esp8266/data
downlink  dongda/esp8266/cmd
client id "ESP8266Client-" + random hex below 0xFFFF
```

Uplink, one line per second (values from [docs/mqtt-payload.png](docs/mqtt-payload.png), the client's pretty-printed view of two consecutive frames):

```json
{"temp":14.3,"hum":62.49,"tds":55.81,"flowRate":1470,"Total":4312,"Current":4312}
```

Downlink is an object with one `cmd` key, e.g. `{"cmd":"pump"}`. On connect the sketch publishes the literal `hello world` to the uplink topic and subscribes to `inTopic` and the downlink topic; nothing ever publishes to `inTopic`.

### 6.4 Command set

| Command | Serial | MQTT `{"cmd": ...}` | Effect |
|---|---|---|---|
| `help` | yes | no | prints the built-in list, which omits `setXX` and `reset` |
| `pump` / `wash` / `stop` | yes | yes | zero `Current_flow` and start main flow / start drain → air release / all outputs LOW; start only in idle |
| `clear` | yes | yes | `Total_flow = 0`, `EEPROM.put` + `commit()` |
| `set01`…`set51` / `set00`…`set50` | yes | `"01"`…`"51"` / `"00"`…`"50"` | A0–A5 HIGH / LOW; first digit = pin 0–5, second = level |
| `ssid x` / `password x` | yes | no | replace the value in RAM and echo it |
| `save wifi` | yes | no | write SSID, password, magic; `commit()`; echo both |
| `reset` | yes | no | `ESP.reset()` |

### 6.5 Credential file

```c
// firmware/WaterPurifier/config.h — copied from config.h.example, git-ignored
#pragma once
#define WIFI_SSID     "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"
```

The macros only initialise the global `ssid` / `password` strings at boot; the connection starts from the EEPROM branch of `WiFiTask::update()`, which requires the magic byte (§11, item 1).

## 7. Quick start

Prerequisites: Arduino IDE with the ESP8266 core (board "NodeMCU 1.0 (ESP-12E Module)") and the libraries `LiquidCrystal_PCF8574`, `Adafruit AHTX0` (with Unified Sensor and BusIO), `PubSubClient`, `ArduinoJson` (v6 API, `DynamicJsonDocument`); `Ticker`, `Wire` and `EEPROM` ship with the core.

```bash
cd WaterPurifier
cp firmware/WaterPurifier/config.h.example firmware/WaterPurifier/config.h
$EDITOR firmware/WaterPurifier/config.h        # set WIFI_SSID and WIFI_PASSWORD
```

Open `firmware/WaterPurifier/WaterPurifier.ino`, select board and port, upload, then open the Serial Monitor at 115200. On a board whose EEPROM was never written, store the credentials once, then drive the machine:

```text
ssid <your-ssid>
password <your-password>
save wifi
reset
pump        # or wash / stop / clear
```

Build and run the fault prototype on the host:

```bash
gcc -std=c11 -Wall -Wextra -o /tmp/waterpurifier-error experiments/fault-protection/Error.c
/tmp/waterpurifier-error
# 系统已锁机保护！故障码：0x42
```

`Battery.c` defines `setup()` / `loop()` for an ESP32 but has a `.c` extension and no includes; the Arduino build compiles `.c` as C, where `Serial` does not exist, so it must be renamed to `.ino` or `.cpp` before it builds.

## 8. Reproducing and operating it

| Task | Command | Output |
|---|---|---|
| Build and run the fault prototype | `gcc -std=c11 -Wall -Wextra -o /tmp/waterpurifier-error experiments/fault-protection/Error.c && /tmp/waterpurifier-error` | no warnings; `系统已锁机保护！故障码：0x42`; exit code 0 |
| Flash the firmware | Arduino IDE → Upload | serial log starting with `System starting...` |
| Watch telemetry | `mosquitto_sub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/data -v` | one JSON line per second while WiFi and MQTT are up |
| Start the main flow remotely | `mosquitto_pub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/cmd -m '{"cmd":"pump"}'` | `mqqt pump start` on the console |
| Drive one output remotely | `mosquitto_pub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/cmd -m '{"cmd":"41"}'` | A4 HIGH (UV on) |
| Zero the total counter | `mosquitto_pub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/cmd -m '{"cmd":"clear"}'` | `Total_flow = 0` at EEPROM 128 |
| Drive the expander from the console | `set41` / `set40` in the Serial Monitor | A4 HIGH / LOW |

There is no fixture, dataset or golden output to reproduce: the only recorded artefacts are the two images in `docs/` and the `0x42` line. MQTT commands take effect after the broker round-trip, and the sketch sends no acknowledgement.

## 9. Code-documentation mapping

| Documented claim | Code | Status |
|---|---|---|
| 5 min pump, 2 min drain, 10 s air release; two flows | duration constants, `currentProcess`, `startMainProcess()`, `startForceDrain()` | ✅ |
| A button stops a running cycle; presses in the first 10 s are ignored | `loop()` button block, `elapsed > 10 * 1000` | ✅ guard restarts per phase |
| Total flow at EEPROM 128; `clear` zeroes it | `FLOW_ADDR`, `clear` branch | ✅ |
| LCD `0x27` 20×4, AHT10 `0x38`, expander `0x26` | `lcd(0x27)`, `aht.begin()`, `mcp.begin(6)` | ✅ |
| Flow factor 450 | `FLOW_FACTOR` never used; `OnesecondTimer()` uses `60 * 1500 / 4100` | ⚠️ dead constant |
| 20 ms debounce | `DEBOUNCE_TIME` unused; `scanKeys()` needs 10 samples at 1 ms | ⚠️ |
| Temperature compensation | coefficient is `1.0 + 0.02 * (25.0 - 25.0)` = 1.0 | ⚠️ disabled |
| TDS curve `y = 66.71x³ − 127.93x² + 428.7x`, R² = 1 | firmware cubic × 0.5 | ✅ same fit; the plot says NTU, the firmware prints ppm |
| Three buttons | button 3 falls through to `default:` | ⚠️ no action |
| `help` lists the command set | `showHelp()` omits `setXX` and `reset` | ⚠️ |
| WiFi credentials come from `config.h` | macros initialise `ssid` / `password`; `WiFi.begin()` only runs after the EEPROM magic check | ⚠️ §11, item 1 |
| `save wifi` echoes the password; only `save wifi` triggers a save | the echo is real, but `if (param = "wifi")` is an assignment | ⚠️ any `save <arg>` writes |
| Fault codes and latch-off | `experiments/fault-protection/Error.c` | ⚠️ host prototype, not linked into the firmware |
| Battery voltage measurement | `experiments/battery-voltage/Battery.c` | ⚠️ ESP32 only, `.c` extension |
| Six-field MQTT frame | `publishSensorData()` | ✅ |

## 10. Hardware, deployment and security

### 10.1 Hardware and deployment constraints

- Three I²C devices share one bus without collision: LCD `0x27`, AHT10 `0x38`, MCP23017 `0x26`. The expander address comes from straps; `mcp.begin(6)` writes only the low three bits.
- The firmware drives logic-level outputs only. The repository has no relay, driver or power-stage schematic, so the stage between the expander and the pumps, valves and UV lamp is not documented here.
- `Battery.c` measures a 12 V rail through a 100 k / 30 k divider (ratio 4.333, 14.3 V at full scale) on an ESP32 `ADC_PIN 34`, which does not exist on the ESP8266.
- The cycle is open loop: no flow, pressure or level feedback gates a transition, so a dry run still pumps for the full 300 s.

### 10.2 Security posture

- **No credentials in the tree.** `firmware/WaterPurifier/config.h` holds the real values, is listed in `.gitignore` and is absent from the repository; only `config.h.example` with `YOUR_WIFI_SSID` / `YOUR_WIFI_PASSWORD` is committed, and no real SSID or password appears in any source file.
- **The console echoes secrets.** `save wifi` prints the SSID and password, and `password x` echoes the value as typed; both land in any captured serial log.
- **Credentials are stored in plain text** in EEPROM at offsets 0 and 64.
- **MQTT is unauthenticated and unencrypted**: public broker, port 1883, no username, password or TLS. Anyone who knows `dongda/esp8266/cmd` can switch pumps, valves and the UV lamp or start a 430 s cycle.
- **The downlink bypasses the state machine.** `{"cmd":"41"}` writes one output directly, even mid-cycle, so a remote command can leave the machine in a state the sequencer never produces.
- **No transport hardening**: no last-will, no QoS requested, no publish return-code check, no rate limit, no authentication beyond the topic name.

## 11. Limitations and future work

1. **`config.h` alone does not connect.** `WiFiTask::update()` calls `WiFi.begin()` only where EEPROM byte 1023 equals `0xAA`; on a blank EEPROM the task stays in `WIFI_IDLE` and the compile-time macros are never used. Credentials must be saved once over the console.
2. **The flow constant is dead code.** `FLOW_FACTOR 450.0` is unused, the live formula is `pulseCount * 60 * 1500 / 4100`, its unit is declared ml/min but printed as ml/s, and no calibration procedure or reference volume exists.
3. **TDS scaling and units disagree.** The 10-bit ADC is divided by 4096, compensation is pinned to 1.0, the firmware labels the cubic ppm while the plot labels it NTU, and `Error.c` treats TDS and turbidity as one input.
4. **`save` checks its argument by assignment.** `if (param = "wifi")` overwrites `param`, so `save anything` writes the credentials; the SSID write is unbounded within its slot and a 64-character password overwrites the float at 128.
5. **Button 3 does nothing** (only `BUTTON1_PIN` and `BUTTON2_PIN` have cases), and `DEBOUNCE_TIME` is unused.
6. **The stop guard is per phase.** `elapsed` restarts with each state, so the first 10 s of every phase swallow stop presses, including after a transition the user did not cause.
7. **The MQTT publish is unchecked.** `client.publish()` return codes are ignored, the library's default packet buffer applies, and `hello world` is published to the telemetry topic on connect, breaking strict JSON subscribers until the next frame.
8. **Persistence is coarse.** `EEPROM.put()` only updates the RAM buffer each second; the commit happens in `stopState()`, so a power cut loses the accumulation since the last phase change.
9. **Nothing is built or tested automatically.** There is no CI, build script or test, and the firmware was not compiled during this review (no ESP8266 toolchain was available), so build statements here are read from the code rather than executed.
10. **The fault logic is not wired in.** `Error.c` is a host program; no path in the controller sets a fault code or latches the machine off.

Future work, in the order the code suggests: make `config.h` the real connect source and fall back to EEPROM only when set; calibrate the flow constant against a measured volume and fix the unit labels; bound the credential writes and replace the `save` assignment with a comparison; promote `Error.c` into the actuator path as a real latch; move the broker behind TLS with credentials or onto a local network; compile the sketch in CI.

## 12. Citation, license and acknowledgements

### Citation

The repository ships no `CITATION.cff` and no publication. The only citable identifier is the filing recorded in [Invention.png](Invention.png): CNIPA application **202410859099.4**, filed **2024-06-28**, title *一种可循环反冲洗的智能抑菌便携式净水系统及其净水器*, applicant 侥东（上海）实业有限公司, inventors 主双刚, 张佳宇, 衣依, 宓孝同, 10 claims. The image is a filing receipt, not a granted patent and not the application text.

### License

**There is no `LICENSE` file in this repository, and no license is declared in any source file.** Without an explicit license, default copyright rules apply: the code may be read, but reuse, modification and redistribution are not granted by the repository itself. Anyone who needs a license must obtain it from the copyright holder. The patent application above is separate from any copyright license for this code.

### Acknowledgements

The repository records no acknowledgements, funding statement or third-party attribution. `MCP23017.h` / `.cpp` implement the register map of the Microchip MCP23017 and are kept in-tree as a local library; neither file carries an upstream license header. `docs/tds-curve.png` and `docs/mqtt-payload.png` are a spreadsheet plot and a client screenshot; no source data or capture script is included.
