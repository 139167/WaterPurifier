# WaterPurifier

[English](README.md) | **简体中文**

**ESP8266 净水器控制器**
抽水、排水、排空气的时序控制，TDS 与温湿度监测，20×4 LCD 显示与 MQTT 上报

[![ESP8266](https://img.shields.io/badge/ESP8266-Arduino-000000?logo=espressif&logoColor=white)](#6-接口与配置)
[![Arduino IDE](https://img.shields.io/badge/Arduino_IDE-sketch-00979D?logo=arduino&logoColor=white)](#7-快速开始)
[![MQTT](https://img.shields.io/badge/MQTT-PubSubClient-660066?logo=mqtt&logoColor=white)](https://github.com/knolleary/pubsubclient)
[![Hardware](https://img.shields.io/badge/Hardware-MCP23017_%2B_20x4_LCD-1f6feb)](#10-硬件部署与安全)
[![License](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

> **项目类型**：便携式、可反冲洗净水器的固件；仓库内另附中国专利申请 202410859099.4 的受理通知书（[Invention.png](Invention.png)）
>
> **作者**：宓孝同（Xiaotong Mi），[LICENSE](LICENSE) 中的版权持有人
>
> **硬件**：NodeMCU ESP8266（ESP-12E）/ MCP23017 I²C 扩展芯片 / 20×4 PCF8574 LCD / AHT10 / 模拟 TDS 探头 / 脉冲输出流量计

`firmware/WaterPurifier/` 就是完整的控制器：四状态机通过 MCP23017 驱动两台泵、两个电磁阀与一支 UV 灯，每秒采样一次 TDS、温度、湿度与流量，把同样的数值显示在 20×4 LCD 上并以 JSON 经 MQTT 上报。`experiments/` 保留了两段在主固件之外验证过的原型程序——ESP32 的电池电压分压采样，以及 PC 端的故障码模型。仓库不含测试套件、构建脚本，也不含任何基准数据。

---

## 目录

- [1. 背景与目标](#1-背景与目标)
- [2. 设计概览](#2-设计概览)
- [3. 已验证的行为](#3-已验证的行为)
- [4. 仓库结构](#4-仓库结构)
- [5. 代码结构](#5-代码结构)
- [6. 接口与配置](#6-接口与配置)
- [7. 快速开始](#7-快速开始)
- [8. 使用与复现](#8-使用与复现)
- [9. 代码与文档对照](#9-代码与文档对照)
- [10. 硬件、部署与安全](#10-硬件部署与安全)
- [11. 局限与后续工作](#11-局限与后续工作)
- [12. 引用、许可与致谢](#12-引用许可与致谢)

---

## 1. 背景与目标

便携式净水器的典型用法是"按一下就走"：抽水、排空膜壳积水、排空气必须自动跑完，同时水质与累计产水量要能在远端看到。控制器还得同时承受公共 broker、与三个器件共享的 I²C 总线，以及用户在任意时刻误按停止。

1. **确定性的阶段时序。** 300 s 抽水、120 s 排水、10 s 排空气，计时基于 `millis()` 差值而不是 `delay()`，因此阶段运行期间串口、按键与 MQTT 都保持响应。
2. **引脚预算。** 五路继电器加一块显示屏无法塞进 ESP8266 可用的 GPIO，因此执行器全部挂在 I²C `0x26` 的 16 位 MCP23017 上，只占两个引脚。
3. **一套锁机式故障模型。** 滤芯爆裂、电磁阀卡死、超温、湿度泄漏组成位掩码，其中两个严重位会锁住整机直到手动复位；该逻辑目前只作为 PC 端原型 `Error.c` 存在。

## 2. 设计概览

| 组件 | 设计 |
|---|---|
| 主控与运行时 | ESP8266 NodeMCU，Arduino 框架，单线程 `loop()`；串口 115200 |
| 执行器 | MCP23017 位于 I²C `0x26`；A0–A4 = 电机 1、电磁阀 1、电机 2、电磁阀 2、UV 灯；A0–A5 为输出 |
| 流程控制 | `IDLE` / `PUMP` / `WATER_DRAIN` / `AIR_RELEASE`；300 / 120 / 10 s；主流程与强制排水 |
| 水质采集 | `A0` 上的 TDS 探头配三次拟合；AHT10 采集温度与相对湿度 |
| 流量计量 | `GPIO14` 上升沿脉冲计数，1 s 采样窗口，累计值持久化 |
| 本地交互 | `0x27` 的 20×4 PCF8574 LCD，含 6 个自定义信号格；按键位于 `GPIO12` / `GPIO13` / `GPIO10` |
| 网络 | 非阻塞 WiFi STA 状态机，随后由 `PubSubClient` 以 1 Hz 收发 MQTT |
| 持久化 | 1 KiB EEPROM 模拟区：SSID、密码、校验字节、float 累计流量 |

一个流程运行期间，状态机是扩展芯片的唯一写入者；但控制台与 MQTT 下行都能直接改单个输出、绕过状态机（§11）。

## 3. 已验证的行为

**本仓库没有做任何定量基准测试。** 所有文件中都不存在吞吐、精度、时延、功耗或可靠性测量，下文也不声称任何此类结果。以下表格只记录代码实际做了什么、`docs/` 中两张截图显示了什么，以及编译后的原型程序打印了什么。

### 3.1 流程状态与输出电平

| 状态 | 进入方式 | 持续时间 | 下一状态 |
|---|---|---|---|
| `STATE_IDLE` | 上电、`stop`、流程结束 | — | — |
| `STATE_PUMP` | `pump` / `{"cmd":"pump"}`、按键 1 | 300 s（`PUMP_DURATION`） | `currentProcess == 1` 时排水，否则回空闲 |
| `STATE_WATER_DRAIN` | 抽水结束、`wash` / `{"cmd":"wash"}`、按键 2 | 120 s（`WATER_DRAIN_DURATION`） | 排空气 |
| `STATE_AIR_RELEASE` | 排水结束 | 10 s（`AIR_RELEASE_DURATION`） | 空闲，`currentProcess = 0` |

主流程 = 300 + 120 + 10 = 430 s，强制排水 = 120 + 10 = 130 s。两条流程都只在 `STATE_IDLE` 时启动。

| MCP23017 输出 | `PUMP` | `WATER_DRAIN` | `AIR_RELEASE` | `IDLE` |
|---|---|---|---|---|
| A0 `MOTOR1_PIN` | HIGH | LOW | LOW | LOW |
| A1 `VALVE1_PIN` | LOW | HIGH | HIGH | LOW |
| A2 `MOTOR2_PIN` | HIGH | HIGH | HIGH | LOW |
| A3 `VALVE2_PIN` | LOW | HIGH | LOW | LOW |
| A4 `UV_PIN` | HIGH | LOW¹ | LOW¹ | LOW |

¹ 排水与排空气函数从不写 `UV_PIN`；A4 为低是因为每次状态切换前都会先调用 `stopState()`。电机 1 只在抽水阶段运行，电机 2 在三个工作阶段都运行。

### 3.2 时序常量

| 常量 / 代码 | 取值 | 作用 |
|---|---|---|
| `PUMP_DURATION` / `WATER_DRAIN_DURATION` / `AIR_RELEASE_DURATION` | 300000 / 120000 / 10000 ms | 各阶段长度 |
| `elapsed > 10 * 1000` | 10 s | 停止按键在**当前阶段**前 10 s 内被忽略；`elapsed = millis() - stateStartTime`，每次 `changeState()` 都重置 |
| `scanKeys()`，由 `OneMillsecondTicker` 触发 | 1 ms，连续 10 次一致 | 消抖，每个新电平约需 10 ms |
| `OnesecondTicker.attach(1.0, ...)` | 1 s | 采样、刷新 LCD、发布 MQTT、累计流量 |
| `connectTimeout` / `retryInterval` / `maxRetries` | 10000 ms / 30000 ms / 3 | WiFi 尝试超时、重试间隔、进入 `WIFI_FAIL` 前的次数 |

### 3.3 采集、计量与标定算式

```c
voltage = (adcRawValue / 4096.0) * 3.300 * 1.15;                 // TDS 探头，A0
compensationCoefficient = 1.0 + 0.02 * (25.0 - 25.0);            // == 1.0
compensationVolatge     = voltage / compensationCoefficient;     // 下式中的 v
tdsValue  = (133.42*v*v*v - 255.86*v*v + 857.39*v) * 0.5;        // 以 ppm 打印
flowRate  = count * 60 * 1500 / 4100;                           // 每 1 s，声明单位 ml/min
Total_flow   = Total_flow + flowRate/60;                        // 仅 STATE_PUMP
Current_flow = Current_flow + flowRate/60;
EEPROM.put(FLOW_ADDR, Total_flow);                              // commit 发生在 stopState()
```

- 三次多项式 × 0.5 与 [docs/tds-curve.png](docs/tds-curve.png) 中的曲线完全一致：`y = 66.71x³ − 127.93x² + 428.7x`，R² = 1（133.42/2、255.86/2、857.39/2）。
- [docs/mqtt-payload.png](docs/mqtt-payload.png) 的流量截图与 `flowRate / 60` 自洽：1470 → 相隔一秒的两帧之间增加 24.5（Total 4312 → 4336.5）。
- 电压除以 4096（12 位满量程），而 ADC 是 10 位，所以算出的电压约为引脚实际电压的四分之一；温度补偿在构造上恒为 1.0。

![标准 TDS 曲线：横轴电压、纵轴 NTU](docs/tds-curve.png)

### 3.4 遥测帧与显示

上行报文由字符串拼接成单行 JSON，WiFi 与 MQTT 都就绪时每秒发布一次；字段取值来自截图。

| JSON 字段 | 来源 | 显示单位 |
|---|---|---|
| `temp` | `m_temperature.temperature` | °C |
| `hum` | `m_humidity.relative_humidity` | % rH |
| `tds` | `tdsValue` | ppm |
| `flowRate` | `flowRate` | 日志写 "ml/s"，变量声明为 `ml/min` |
| `Total` / `Current` | `Total_flow` / `Current_flow` | 原始值；LCD 显示各自除以 1000 |

LCD 第 0 行：`flowRate`、当前阶段已运行秒数、第 19 列的信号格。第 1 行：总流量与当前流量除以 1000。第 2 行：温度与湿度。第 3 行：`tdsValue`。信号格按 `WiFi.RSSI()` 选取——`> -50` 5 格、`> -60` 4 格、`> -70` 3 格、`> -80` 2 格、`> -90` 1 格，低于 −90 无分支命中，WiFi 断开时写 0 号图案。

![相隔一秒的两帧上报报文](docs/mqtt-payload.png)

### 3.5 故障码原型

`experiments/fault-protection/Error.c` 是 PC 端程序；固件内没有故障码、没有锁机状态，也没有任何位置调用这段逻辑。

| 位 | 宏 | 代码中的触发条件 | 级别 |
|---|---|---|---|
| `0x01` | `ERR_FLOW_ABNORMAL` | `flow_ratio < 0.1` 且不是阀卡死关闭 | 故障 |
| `0x02` | `ERR_TDS_TURBID_HIGH` | `tds_turbid > 1.3 * tds_base` | 故障 |
| `0x04` | `ERR_TEMP_OVER` | `temp > 50.0` | 故障 |
| `0x08` | `ERR_HUMID_LEAK` | `humidity > 75.0` | 故障 |
| `0x10` | — | 未使用 | — |
| `0x20` | `ERR_VALVE_STUCK` | 阀应开而 `flow_ratio < 0.05`，或阀应关而 `flow_ratio > 0.1` | 严重，锁机 |
| `0x40` | `ERR_FILTER_BROKEN` | `flow_ratio > 1.5` 且 `tds_turbid > 1.8 * tds_base` | 严重，锁机 |

示例 `main()` 输入 `flow_ratio = 1.8`、`tds_turbid = 200`、`tds_base = 100`、`temp = 25`、`humidity = 60`、阀应开：同时置起 `0x40`（流量与 TDS 双高）与 `0x02`（TDS 超过 1.3 倍），于是打印 `系统已锁机保护！故障码：0x42` 并返回 `SYSTEM_LOCKED`；`gcc -std=c11 -Wall -Wextra` 无任何警告。`FLOW_NORM_MIN`（0.7）只定义、从未被引用。

## 4. 仓库结构

```
WaterPurifier/
├── README.md                       英文版（默认）
├── README.zh-CN.md                 本文件（中文版）
├── LICENSE                         MIT
├── .gitignore                      忽略 config.h、macOS/编辑器文件与编译产物
├── Invention.png                   申请号 202410859099.4 的受理通知书
├── docs/
│   ├── tds-curve.png               标准 TDS 曲线，横轴电压、纵轴 NTU（R² = 1）
│   └── mqtt-payload.png            数据主题上先后收到的两帧报文
├── firmware/WaterPurifier/         Arduino sketch 目录（目录名必须与 .ino 同名）
│   ├── WaterPurifier.ino           状态机、采集、LCD、按键、WiFi、MQTT、控制台
│   ├── config.h.example            WiFi 凭据模板
│   ├── MCP23017.h                  扩展芯片类与寄存器表
│   ├── MCP23017.cpp                寄存器级 I²C 驱动
│   └── config.h                    ← 仅本地存在，由模板复制，已被忽略，不在仓库中
└── experiments/
    ├── battery-voltage/Battery.c   ESP32 12 V 分压原型（ADC34，100 k / 30 k）
    └── fault-protection/Error.c    故障位掩码与锁机模型，含 main()，宿主机编译
```

> `config.h` 是刻意不入库的：主程序 `#include` 了它，首次编译前必须自行创建（§7）。sketch 目录名必须保持 `WaterPurifier`，Arduino IDE 才能正常打开 `.ino`。

## 5. 代码结构

### 5.1 分层

| 层 | 文件 | 职责 |
|---|---|---|
| **执行器驱动** | `MCP23017.h`、`MCP23017.cpp` | `begin(0..7)` 设定 I²C 偏移；`pinMode` / `digitalWrite` / `digitalRead`，GPIOAB 整口读写，中断配置（未使用） |
| **流程控制** | `WaterPurifier.ino` — `changeState()`、`startMainProcess()`、`startForceDrain()`、`loop()` | 阶段计时、两条流程、10 s 停止保护、按键事件 |
| **采集** | `WaterPurifier.ino` — `OnesecondTimer()`、`pulseCounter()`、`publishSensorData()` | TDS 换算、AHT10 读取、脉冲累计、1 Hz 组帧 |
| **本地交互** | `WaterPurifier.ino` — `setup()` 中的 LCD 段、`scanKeys()` | 20×4 版面、6 个自定义字符、1 ms 消抖扫描 |
| **网络** | `WaterPurifier.ino` — `WiFiTask`、`reconnect()`、`callback()` | STA 状态机、MQTT 连接/发布/订阅、命令分发 |
| **持久化** | `WaterPurifier.ino` — `EEPROM.*`、`processCommand()` | 凭据与累计流量布局、`clear`、`save wifi` |

### 5.2 数据流

```mermaid
flowchart LR
    TDS[TDS 探头 A0] --> TICK[1 s 定时]
    AHT[AHT10 0x38] --> TICK
    FLOW[流量脉冲 GPIO14] --> TICK
    TICK --> UI[LCD 0x27]
    TICK --> EEP[(EEPROM 1 KiB)]
    TICK --> MQ[PubSubClient]
    KEY[按键] --> SM[状态机]
    CMD[命令解析] --> SM
    CMD --> MCP[MCP23017 0x26]
    SM --> MCP
    MCP --> RELAY[电机 / 电磁阀 / UV]
    EEP --> WIFI[WiFiTask]
    WIFI --> MQ
    MQ --> CMD
```

### 5.3 核心模块职责

| 文件 | 说明 |
|---|---|
| `WaterPurifier.ino` | 全部应用逻辑，838 行：`WiFiTask`（五个状态、10 s 超时、30 s 重试、3 次上限）、`Button` 消抖结构、四个状态函数、1 s 回调、含 6 个 `createChar` 图案的 LCD 渲染、`cmd` 分支链、控制台解析与 `loop()` |
| `MCP23017.h` | 类声明与 A/B 寄存器表（`IODIR`、`IPOL`、`GPINTEN`、`DEFVAL`、`INTCON`、`IOCON`、`GPPU`、`INTF`、`INTCAP`、`GPIO`、`OLAT`），`MCP23017_ADDRESS 0x20` |
| `MCP23017.cpp` | 每次调用读写一个寄存器；`digitalWrite()` 先读 OLAT、改一位、再写 GPIO；`begin(addr)` 将地址限制在 0–7 并把两个端口设为输入 |
| `config.h.example` | 共 5 行：`#pragma once` 与两个占位取值的 `WIFI_*` 宏 |
| `Battery.c` | ESP32 原型：`R1 = 100000`、`R2 = 30000`、`ADC_PIN = 34`，每 500 ms 读一次 `analogRead` |
| `Error.c` | 宿主机原型：阈值宏、`check_device_fault()`、粘滞的 `g_system_locked`、`system_reset_lock()`、打印 `0x42` 的示例 `main()` |

## 6. 接口与配置

### 6.1 引脚与总线

| 信号 | 引脚 / 地址 | 配置 |
|---|---|---|
| TDS 探头 | `A0`（`TdsSensorPin`） | `INPUT`，每秒一次 `analogRead` |
| 流量计 | `GPIO14`（`FLOW_SENSOR_PIN`） | `INPUT`，`attachInterrupt(..., RISING)` |
| 按键 1 / 2 / 3 | `GPIO12` / `GPIO13` / `GPIO10` | `INPUT_PULLUP`，按下为低 |
| LCD | I²C `0x27` | `LiquidCrystal_PCF8574 lcd(0x27)`，`begin(20, 4)`，背光 127 |
| AHT10 | I²C `0x38` | `Adafruit_AHTX0 aht`，`aht.begin()` 使用库默认地址 |
| MCP23017 | I²C `0x26` | `mcp.begin(6)` → `0x20 \| 6`；地址跳线 A2 A1 A0 = 110 |
| 控制台 | USB 串口 | 115200 |

输出为 `MOTOR1_PIN`（0）、`VALVE1_PIN`（1）、`MOTOR2_PIN`（2）、`VALVE2_PIN`（3）、`UV_PIN`（4）；各状态电平见 §3.1。每次写入都是对单个寄存器的"读-改-写"，改一路继电器也会先读回整个端口。

### 6.2 EEPROM 布局

| 偏移 | 字节数 | 内容 | 写入者 |
|---|---|---|---|
| `0` | 最多 64 | SSID，以 NUL 结尾（`SSID_ADDR`） | `save wifi` |
| `64` | 最多 960 | 密码，以 NUL 结尾（`PASS_ADDR`） | `save wifi` |
| `128` | 4 | `Total_flow`（`float`，`FLOW_ADDR`） | 抽水期间的 1 s 定时；`clear` |
| `1023` | 1 | 校验字节 `0xAA`（`MAGIC_NUM`） | `save wifi` |

密码的读取范围是 64 到 1022，因此 64 字符及以上的密码会覆盖到偏移 128 的 float；SSID 的写入同样没有对其 64 字节槽位做长度检查。

### 6.3 MQTT 接口

```text
broker    broker-cn.emqx.io:1883     明文 TCP，无账号，无 TLS
上行      dongda/esp8266/data
下行      dongda/esp8266/cmd
client id "ESP8266Client-" + 小于 0xFFFF 的随机十六进制
```

上行，每秒一行（数值取自 [docs/mqtt-payload.png](docs/mqtt-payload.png)，该图是客户端对连续两帧的美化显示）：

```json
{"temp":14.3,"hum":62.49,"tds":55.81,"flowRate":1470,"Total":4312,"Current":4312}
```

下行是只含一个 `cmd` 键的对象，例如 `{"cmd":"pump"}`。连接成功后，程序会向上行主题发布字面量 `hello world`，并同时订阅 `inTopic` 与下行主题；`inTopic` 从来没有任何一方发布。

### 6.4 命令表

| 命令 | 串口 | MQTT `{"cmd": ...}` | 作用 |
|---|---|---|---|
| `help` | 是 | 否 | 打印内置列表，其中不含 `setXX` 与 `reset` |
| `pump` / `wash` / `stop` | 是 | 是 | 清零 `Current_flow` 并启动主流程 / 启动排水 → 排空气 / 全部输出置低；仅在空闲时启动 |
| `clear` | 是 | 是 | `Total_flow = 0`，`EEPROM.put` + `commit()` |
| `set01`…`set51` / `set00`…`set50` | 是 | `"01"`…`"51"` / `"00"`…`"50"` | A0–A5 置高 / 置低；首位 = 引脚 0–5，末位 = 电平 |
| `ssid x` / `password x` | 是 | 否 | 替换内存中的值并回显 |
| `save wifi` | 是 | 否 | 写入 SSID、密码、校验字节，`commit()`，回显两者 |
| `reset` | 是 | 否 | `ESP.reset()` |

### 6.5 凭据文件

```c
// firmware/WaterPurifier/config.h — 由 config.h.example 复制而来，已被 .gitignore 排除
#pragma once
#define WIFI_SSID     "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"
```

这两个宏只在启动时初始化全局 `ssid` / `password` 字符串；连接由 `WiFiTask::update()` 中读取 EEPROM 的分支发起，而该分支要求校验字节已存在（§11 第 1 条）。

## 7. 快速开始

前置条件：Arduino IDE 并安装 ESP8266 core（开发板选 "NodeMCU 1.0 (ESP-12E Module)"），以及库 `LiquidCrystal_PCF8574`、`Adafruit AHTX0`（含 Unified Sensor 与 BusIO）、`PubSubClient`、`ArduinoJson`（v6 API，`DynamicJsonDocument`）；`Ticker`、`Wire`、`EEPROM` 随 core 提供。

```bash
cd WaterPurifier
cp firmware/WaterPurifier/config.h.example firmware/WaterPurifier/config.h
$EDITOR firmware/WaterPurifier/config.h        # 填入 WIFI_SSID 与 WIFI_PASSWORD
```

打开 `firmware/WaterPurifier/WaterPurifier.ino`，选好开发板与端口，上传，再以 115200 打开串口监视器。若这块板子的 EEPROM 从未写过配置，先存一次凭据，再操作机器：

```text
ssid <你的 SSID>
password <你的密码>
save wifi
reset
pump        # 或 wash / stop / clear
```

在宿主机上编译并运行故障原型：

```bash
gcc -std=c11 -Wall -Wextra -o /tmp/waterpurifier-error experiments/fault-protection/Error.c
/tmp/waterpurifier-error
# 系统已锁机保护！故障码：0x42
```

`Battery.c` 为 ESP32 定义了 `setup()` / `loop()`，但扩展名是 `.c` 且没有任何 include；Arduino 构建会把 `.c` 当 C 编译，而 C 里没有 `Serial` 对象，因此必须改名为 `.ino` 或 `.cpp` 才能编译。

## 8. 使用与复现

| 任务 | 命令 | 产出 |
|---|---|---|
| 编译并运行故障原型 | `gcc -std=c11 -Wall -Wextra -o /tmp/waterpurifier-error experiments/fault-protection/Error.c && /tmp/waterpurifier-error` | 无警告；`系统已锁机保护！故障码：0x42`；退出码 0 |
| 烧录固件 | Arduino IDE → 上传 | 以 `System starting...` 开始的串口日志 |
| 观察遥测 | `mosquitto_sub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/data -v` | WiFi 与 MQTT 就绪时每秒一行 JSON |
| 远程启动主流程 | `mosquitto_pub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/cmd -m '{"cmd":"pump"}'` | 控制台打印 `mqqt pump start` |
| 远程驱动一路输出 | `mosquitto_pub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/cmd -m '{"cmd":"41"}'` | A4 置高（UV 开） |
| 累计流量清零 | `mosquitto_pub -h broker-cn.emqx.io -p 1883 -t dongda/esp8266/cmd -m '{"cmd":"clear"}'` | EEPROM 偏移 128 写入 `Total_flow = 0` |
| 从控制台驱动扩展芯片 | 串口监视器输入 `set41` / `set40` | A4 置高 / 置低 |

没有需要复现的夹具、数据集或基准输出：唯一的记录产物就是 `docs/` 里两张图和上面那行 `0x42`。MQTT 命令要经过 broker 往返才生效，程序不回发任何确认。

## 9. 代码与文档对照

| 文档中的说法 | 对应代码 | 状态 |
|---|---|---|
| 抽水 5 分钟、排水 2 分钟、排空气 10 秒；两条流程 | 时长常量、`currentProcess`、`startMainProcess()`、`startForceDrain()` | ✅ |
| 运行中可按键停止；前 10 s 内的按键被忽略 | `loop()` 按键段、`elapsed > 10 * 1000` | ✅ 但保护按阶段重新计时 |
| 累计流量存于 EEPROM 128，`clear` 清零 | `FLOW_ADDR`、`clear` 分支 | ✅ |
| LCD `0x27` 20×4、AHT10 `0x38`、扩展芯片 `0x26` | `lcd(0x27)`、`aht.begin()`、`mcp.begin(6)` | ✅ |
| 流量系数 450 | `FLOW_FACTOR` 从未使用；`OnesecondTimer()` 用 `60 * 1500 / 4100` | ⚠️ 死常量 |
| 20 ms 消抖 | `DEBOUNCE_TIME` 未使用；`scanKeys()` 需 1 ms × 10 次 | ⚠️ |
| 温度补偿 | 系数为 `1.0 + 0.02 * (25.0 - 25.0)` = 1.0 | ⚠️ 实际关闭 |
| TDS 曲线 `y = 66.71x³ − 127.93x² + 428.7x`，R² = 1 | 固件三次式 × 0.5 | ✅ 同一拟合；但图标注 NTU，固件打印 ppm |
| 三个按键 | 按键 3 落入 `default:` | ⚠️ 无功能 |
| `help` 列出全部命令 | `showHelp()` 不含 `setXX` 与 `reset` | ⚠️ |
| WiFi 凭据来自 `config.h` | 宏只初始化 `ssid` / `password`；`WiFi.begin()` 只在 EEPROM 校验通过后调用 | ⚠️ §11 第 1 条 |
| `save wifi` 回显密码，且只有 `save wifi` 才触发保存 | 回显属实，但 `if (param = "wifi")` 是赋值 | ⚠️ 任何 `save <参数>` 都会写入 |
| 故障码与锁机 | `experiments/fault-protection/Error.c` | ⚠️ 宿主机原型，未接入固件 |
| 电池电压测量 | `experiments/battery-voltage/Battery.c` | ⚠️ 仅 ESP32，扩展名 `.c` |
| 六字段 MQTT 报文 | `publishSensorData()` | ✅ |

## 10. 硬件、部署与安全

### 10.1 硬件与部署约束

- 三个 I²C 器件共用一条总线且地址不冲突：LCD `0x27`、AHT10 `0x38`、MCP23017 `0x26`。扩展芯片地址由跳线决定，`mcp.begin(6)` 只写低三位。
- 固件只输出逻辑电平；仓库中没有任何继电器、驱动或功率级原理图，因此扩展芯片到泵、阀、UV 灯之间的这一级在此无法说明。
- `Battery.c` 用 100 k / 30 k 分压（比值 4.333，满量程 14.3 V）在 ESP32 的 `ADC_PIN 34` 上测 12 V 母线，而 ESP8266 并没有这个引脚。
- 流程是开环的：没有任何流量、压力或液位反馈参与阶段切换，空转时抽水阶段照样跑满 300 s。

### 10.2 安全状态

- **仓库中没有真实凭据。** `firmware/WaterPurifier/config.h` 存放真实值，已列入 `.gitignore` 且不在仓库中；入库的只有写着 `YOUR_WIFI_SSID` / `YOUR_WIFI_PASSWORD` 的 `config.h.example`，任何源文件里都没有出现真实 SSID 或密码。
- **控制台会回显密钥。** `save wifi` 会打印 SSID 与密码，`password x` 在输入时也会回显；两者都会落入正在抓取的串口日志。
- **凭据以明文存放在 EEPROM** 偏移 0 与 64 处。
- **MQTT 既无认证也无加密**：公共 broker、1883 端口、无用户名、无密码、无 TLS。知道 `dongda/esp8266/cmd` 的任何人都能开关泵、阀与 UV 灯，或启动一次 430 s 的流程。
- **下行命令绕过状态机。** `{"cmd":"41"}` 会在流程运行中直接改写一路输出，因此远程命令能把机器留在时序逻辑永远不会产生的状态。
- **没有传输加固**：无遗嘱消息、不指定 QoS、不检查 publish 返回值、无频率限制，命令认证仅靠主题名。

## 11. 局限与后续工作

1. **只靠 `config.h` 连不上网。** `WiFiTask::update()` 仅在 EEPROM 第 1023 字节等于 `0xAA` 时调用 `WiFi.begin()`；EEPROM 为空时任务一直停在 `WIFI_IDLE`，编译期宏从未被使用。凭据必须先在控制台上存一次。
2. **流量常量是死代码。** `FLOW_FACTOR 450.0` 未使用，实际公式为 `pulseCount * 60 * 1500 / 4100`，声明单位是 ml/min、日志却打印 ml/s，仓库中也没有标定步骤或基准容积。
3. **TDS 的标度与单位不一致。** 10 位 ADC 却除以 4096，补偿恒为 1.0，固件把结果标成 ppm 而图里标成 NTU，`Error.c` 又把 TDS 与浊度当作同一路输入。
4. **`save` 的参数判断写成了赋值。** `if (param = "wifi")` 会覆盖 `param`，于是 `save any` 都会写入凭据；SSID 写入没有限制在槽内，64 字符的密码会覆盖偏移 128 的 float。
5. **按键 3 没有功能**（只有 `BUTTON1_PIN` 与 `BUTTON2_PIN` 有分支），`DEBOUNCE_TIME` 也未被使用。
6. **停止保护是按阶段的。** `elapsed` 随每个状态重置，因此每个阶段开头 10 s 都会吞掉停止按键，包括用户并未触发的那次切换之后。
7. **MQTT 发布没有任何校验。** `client.publish()` 的返回值被忽略，报文缓冲用库默认值；连接成功后会向遥测主题发一条 `hello world`，让严格的 JSON 订阅端解析失败，直到下一帧。
8. **持久化粒度很粗。** `EEPROM.put()` 每秒只更新 RAM 缓冲，真正的 commit 在 `stopState()`，因此掉电会丢掉上次阶段切换之后的累计量。
9. **没有测试，也没有自动构建。** 仓库没有 CI、构建脚本与测试；本次审阅中固件未被执行编译（环境中没有 ESP8266 工具链），所以文中关于编译的表述来自读代码而非执行。
10. **故障逻辑没有接入。** `Error.c` 是宿主机程序；控制器中没有任何路径会置故障码或锁机。

后续工作，按代码所暴露问题的顺序：让 `config.h` 成为真正的连接来源、仅在已配置时回退 EEPROM；用实测容积标定流量系数并修正单位标注；给凭据写入加长度上限、把 `save` 的赋值改成比较；把 `Error.c` 接入执行器路径成为真实锁机；把 broker 移到带凭据的 TLS 之后或限制在本地网络；在 CI 中编译 sketch。

## 12. 引用、许可与致谢

### 引用

仓库既没有 `CITATION.cff`，也没有对应论文。可引用的唯一标识是 [Invention.png](Invention.png) 中记录的申请：国家知识产权局申请号 **202410859099.4**，申请日 **2024-06-28**，发明名称 *一种可循环反冲洗的智能抑菌便携式净水系统及其净水器*，申请人 侥东（上海）实业有限公司，发明人 主双刚、张佳宇、衣依、宓孝同，权利要求 10 项。该图是受理通知书，不是授权公告，也不是申请文件正文。

### 许可

本项目以 **MIT 许可证**发布，版权归宓孝同（Xiaotong Mi）所有（2026），详见 [LICENSE](LICENSE)。该许可覆盖本固件与 `experiments/` 下的两段原型程序。上述专利申请是另一项权利：MIT 只授予本代码的著作权许可，不构成专利许可，也不覆盖任何第三方硬件设计、厂商库或该申请文件本身。

### 致谢

仓库中没有记录任何致谢、资助声明或第三方归属。`MCP23017.h` / `.cpp` 实现了 Microchip MCP23017 的寄存器映射，以本地库的形式放在 sketch 目录中；这两个文件里没有保留上游的许可证头。`docs/tds-curve.png` 与 `docs/mqtt-payload.png` 分别是表格软件绘制的曲线与 MQTT 客户端截图；仓库中没有对应的原始数据或绘图脚本。
