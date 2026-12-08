# WaterPurifier 净水器控制器

基于 **ESP8266（NodeMCU）** 的净水器固件：抽水 / 排水 / 排空气状态机、TDS 与温湿度采集、
20×4 LCD 显示、物理按键操作，并通过 MQTT 上报数据、接收远程命令。

## 目录结构

```
WaterPurifier/
├── firmware/WaterPurifier/          # 主固件（Arduino sketch，文件夹名必须与 .ino 同名）
│   ├── WaterPurifier.ino            # 主程序：状态机、WiFi、MQTT、LCD、按键、串口命令
│   ├── config.h.example             # WiFi 配置模板（复制为 config.h 后填写）
│   ├── MCP23017.cpp                 # 本地库：I2C 扩展 IO（必须与 .ino 同目录才能编译）
│   └── MCP23017.h
├── experiments/                     # 独立验证程序，不参与主固件编译
│   ├── battery-voltage/Battery.c    # 电池电压分压采样（ESP32，ADC34，100k/30k）
│   └── fault-protection/Error.c     # 故障码与锁机逻辑原型（PC 端 gcc 程序，含 main）
├── docs/
│   ├── tds-curve.png                # TDS/NTU 标定曲线（电压 → NTU）
│   └── mqtt-payload.png             # MQTT 上行报文示例
└── README.md
```

## 硬件与引脚

| 功能 | 接法 |
| --- | --- |
| TDS 传感器 | `A0` 模拟输入（3.3 V 参考） |
| 流量计 | `GPIO14`，上升沿中断计数，`FLOW_FACTOR = 450` |
| 按键 1/2/3 | `GPIO12` / `GPIO13` / `GPIO10`，内部上拉，低电平按下 |
| LCD | I2C `0x27`，20×4（LiquidCrystal_PCF8574） |
| 温湿度 | I2C `0x38`（AHT10/AHT20） |
| MCP23017 | I2C `0x26`（A2A1A0 = 110），扩展输出 A0–A5 |

MCP23017 扩展口：`A0` 抽水泵、`A1` 进水阀、`A2` 排水泵、`A3` 排水阀、`A4` UV 灯。

> 注意：`Battery.c` 使用 `ADC_PIN 34`，这是 **ESP32** 引脚；ESP8266 只有 `A0`，
> 该文件是独立的电池电压测量实验，不能直接并入主固件。

## 运行流程

- **主流程 `pump`**：抽水 5 分钟 → 排水 2 分钟 → 排空气 10 秒 → 空闲
- **强制排水 `wash`**：排水 2 分钟 → 排空气 10 秒 → 空闲
- 运行中按键可停止；开始后 10 秒内的按键会被忽略，防止电机反复启停
- 总流量持久化在 EEPROM（地址 128），`clear` 可清零

## MQTT

- Broker：`broker-cn.emqx.io:1883`
- 上行：`dongda/esp8266/data`，JSON 字段 `temp`、`hum`、`tds`、`flowRate`、`Total`、`Current`
- 下行：`dongda/esp8266/cmd`，与串口命令相同（见下表）

串口 / MQTT 命令：

| 命令 | 作用 |
| --- | --- |
| `help` | 打印命令列表 |
| `pump` / `wash` / `stop` | 启动主流程 / 强制排水 / 停止 |
| `clear` | 清零累计流量并写 EEPROM |
| `set01`…`set51` / `set00`…`set50` | 直接置高/置低 MCP23017 的 A0–A5 |
| `ssid xxx` / `password xxx` / `save wifi` | 设置并保存 WiFi 配置到 EEPROM |
| `reset` | 重启 |

## 编译与运行

**主固件（Arduino IDE）**

1. 把 `firmware/WaterPurifier/config.h.example` 复制为同目录的 `config.h`，填入 WiFi 名称与密码。
2. 打开 `firmware/WaterPurifier/WaterPurifier.ino`（文件夹名与 `.ino` 同名，可正常打开）。
3. 开发板选 NodeMCU 1.0 / Generic ESP8266，波特率 115200。
4. 需安装库：`LiquidCrystal_PCF8574`、`Adafruit AHTX0`（含 Adafruit Unified Sensor）、
   `PubSubClient`、`ArduinoJson`（v6），`Ticker`/`Wire`/`EEPROM` 随 ESP8266 core 提供。

**故障保护原型（PC 端）**

```bash
gcc -std=c11 -Wall -Wextra -o error experiments/fault-protection/Error.c
./error
# 系统已锁机保护！故障码：0x42
```

故障码为位掩码：`0x01` 流量异常、`0x02` TDS/浊度偏高、`0x04` 超温、`0x08` 湿度泄漏、
`0x20` 电磁阀卡死、`0x40` 滤芯爆裂；`0x20`/`0x40` 为严重故障，触发锁机。

## 文档

- `docs/tds-curve.png`：标定曲线，拟合式 `y = 66.71x³ − 127.93x² + 428.7x`（R² = 1），
  x 为传感器电压、y 为 NTU。固件内 `tdsValue` 另用 Espressif 三次拟合
  `(133.42x³ − 255.86x² + 857.39x) × 0.5`。
- `docs/mqtt-payload.png`：MQTT 客户端收到的上行 JSON 实例。

## 安全提醒

WiFi 凭据已从源码中抽离：`config.h` 保存真实值并被 `.gitignore` 排除，仓库里只有
`config.h.example` 模板，因此公开或不公开都不会泄露密码。`save wifi` 仍会在串口回显密码，
调试时注意周围环境。首次烧录前记得先创建 `config.h`，否则编译会因缺少该头文件而失败。

## 本次整理说明

先是文件移动与改名，源码内容未变（SHA-256 逐一校验一致）；随后推送 GitHub 前又将 WiFi
凭据从 `WaterPurifier.ino` 移到 `config.h`。`MQTT.jpg`/`Reg.jpg` 实为 PNG，已改为 `.png`。

| 原路径 | 新路径 |
| --- | --- |
| `test.ino` | `firmware/WaterPurifier/WaterPurifier.ino` |
| `MCP23017.h` / `MCP23017.cpp` | `firmware/WaterPurifier/` |
| `Battery.c` | `experiments/battery-voltage/Battery.c` |
| `Error.c` | `experiments/fault-protection/Error.c` |
| `Reg.jpg` | `docs/tds-curve.png`（原为 PNG 字节，扩展名已纠正） |
| `MQTT.jpg` | `docs/mqtt-payload.png`（同上） |
| `24.py`（0 字节空文件） | 已删除 |

需要还原时按上表反向 `mv` 即可。
