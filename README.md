# waleng_bot · 桌面云台机器人头(ESP32-C3 非语音版)

一个基于 [小智 xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 衍生的桌面"机器人头"固件:双舵机云台 + OLED 表情脸 + 红外跟随 + 触摸交互。**非语音版**——目前没有麦克风/喇叭,音频用占位组件,专注于"动作 + 表情 + 感应"的桌面互动。

> 本仓库同时提供**编译好的固件**(下载即可烧)和**完整源码**(可自行修改重编)。

---

## 功能一览

| 模块 | 说明 |
|---|---|
| 🎯 双舵机云台 | 2× SG90,pan(左右)+ tilt(上下),平滑缓动 |
| 👀 OLED 表情脸 | 128×64 单色 OLED(SH1106/SSD1306),自绘"眼睛"表情 |
| 📡 红外跟随 | 2× FC-51,手挡哪边头转向哪边并持续跟随,移开后回正 |
| ✋ 触摸交互 | TTP223,摸头→抬头看 |
| 🔘 BOOT 按键 | 单击配网/对话 · 双击零点模式 · 长按进校准热点 |
| 📶 联网能力 | WiFi 配网、OTA 升级、MCP 工具(点头/摇头等手势) |
| 🔇 音频 | 无麦克风/喇叭(`DummyAudioCodec` 占位) |

---

## 硬件 & 接线(ESP32-C3 Super Mini)

芯片:**ESP32-C3 / 4MB flash / DIO / 80MHz**

| 引脚 | 接什么 |
|---|---|
| GPIO4 | pan 舵机信号(左右) |
| GPIO5 | tilt 舵机信号(上下) |
| GPIO0 | 左红外 OUT |
| GPIO1 | 右红外 OUT |
| GPIO3 | 触摸 TTP223 OUT |
| GPIO6 / GPIO7 | OLED SDA / SCL(I2C,地址 0x3C) |
| GPIO9 | 板载 BOOT 按键(无需额外接线) |

> ⚡ **供电**:两个 SG90 用 **5V** 供电(外接 5V 更稳),并与板子**共地**。**不要**用 3V3 带舵机。
> 完整引脚/取舍说明见 [`src/main/boards/desk-bot-c3/config.h`](src/main/boards/desk-bot-c3/config.h)。

## ⚠️ 供电安全(务必先读 —— 接错会烧板子)

> **血泪教训**:把供电模块的 3.3V 直接接到 C3 的「3V3」脚,拔插了一次电源,**一次烧掉两块板**。原因是上电瞬间的**过冲尖峰**(万用表抓不到,稳态量仍是 3.3V)直接打穿了芯片,3V3–GND 变成短路。按下面接就不会再烧。

- **给 C3 供电只用这两种之一,绝不要外部电源直灌「3V3」脚**:
  - **USB 供电**(调试/烧录最省事);或
  - 外部 **5V → C3 的「5V」脚**,让板载 LDO 自己产生 3.3V。
  - 为什么:`3V3` 脚是板载稳压的**输出**,从这里灌电会**绕过板子所有保护**,电源上电过冲会直接打穿芯片。
- **舟机用独立 5V**(或模块 5V),与 C3 **共地**;**绝不**用 3V3 带舵机。
- 舟机 5V 上并 **470~1000µF** 电解电容(靠近舵机);每根舵机信号线串 **220Ω~1kΩ** 电阻,挡住 5V 回灌/尖峰。
- **不要带电热插拔**:先接好线,用输出侧开关统一通断;断电先断输出,别猛拔电源输入。

---

## 方式一:直接烧现成固件(无需编译)✅ 推荐先试这个

需要:一块 **ESP32-C3(4MB)** 板子 + USB 线 + 能用 **esptool** 的环境(装了 [ESP-IDF](https://docs.espressif.com/projects/esp-idf/zh_CN/latest/) 或单独 `pip install esptool`)。

### A. 一键脚本(Windows PowerShell)

```powershell
cd firmware
.\flash.ps1                 # 自动识别 C3 的 COM 口
.\flash.ps1 -Port COM7      # 或手动指定串口
```

> ⚠️ 脚本默认用 `C:\Espressif\frameworks\esp-idf-v6.1\export.ps1` 把 esptool 带上 PATH。
> 如果你的 ESP-IDF 装在别处、或单独装了 esptool,请改 [`firmware/flash.ps1`](firmware/flash.ps1) 顶部的路径,或直接用下面的通用命令。

### B. 通用命令(任何平台,装了 esptool 即可)

整片烧合并镜像:

```bash
cd firmware
python -m esptool --chip esp32c3 -p <你的串口> -b 921600 write-flash 0x0 merged-firmware.bin
```

或按分区偏移烧(与出厂一致):

```bash
python -m esptool --chip esp32c3 -p <你的串口> -b 921600 \
  --flash-mode dio --flash-freq 80m --flash-size 4MB write-flash \
  0x0      bootloader.bin \
  0x8000   partition-table.bin \
  0xd000   ota_data_initial.bin \
  0x10000  xiaozhi.bin \
  0x300000 generated_assets.bin
```

| 文件 | 偏移 | 说明 |
|---|---|---|
| `bootloader.bin` | 0x0 | 引导 |
| `partition-table.bin` | 0x8000 | 分区表 |
| `ota_data_initial.bin` | 0xd000 | OTA 数据 |
| `xiaozhi.bin` | 0x10000 | 应用(~1.7MB) |
| `generated_assets.bin` | 0x300000 | 表情/字体等资源 |

---

## 方式二:从源码编译

`src/` 是一个**完整、可独立编译的 ESP-IDF 工程**。

### 1. 装环境

- **ESP-IDF v6.1**(最低 v6.0.1;**不支持** IDF 5.x),按官方文档安装并 `export`
- Python 3、git(首次编译会自动联网拉取 `managed_components/`,版本由 `src/dependencies.lock` 锁定)

### 2. 编译 C3 版本

```bash
cd src
# 加载 ESP-IDF 环境(Windows: . $IDF_PATH\export.ps1 ；Linux/mac: . $IDF_PATH/export.sh)
python scripts/build.py desk-bot-c3 --name desk-bot-c3 --wake-word disabled
```

产物在 `src/build/`(`xiaozhi.bin`、`bootloader/`、`partition_table/` 等),再用方式一的 esptool 命令烧录即可。

> 📄 仓库里的 [`src/rebuild-c3.ps1`](src/rebuild-c3.ps1) 是**作者本机专用**脚本(写死了特定的 IDF/工具链路径),别人需改路径或直接用上面的 `build.py` 命令。

### 还有个 S3 变体

本仓库也带了 ESP32-S3 变体源码:`src/main/boards/desk-bot-s3/`。编译把上面的 `desk-bot-c3` 换成 `desk-bot-s3` 即可(target 为 esp32s3)。

---

## 首次使用

1. 烧录后上电,设备进入配网状态
2. 单击 **BOOT** 进入 WiFi 配网(连它开出的热点,按提示填你的 WiFi)
3. 联网后即可正常使用;摸头、在红外前晃手都会有反应

**BOOT 按键速查**:单击=配网/切换对话 · 双击=零点模式(舵机回中锁死,方便装舵机臂)· 长按≈2 秒=重启进 `JT_CAT` 校准热点网页。

---

## 目录结构

```
.
├─ README.md            ← 本文件
├─ firmware/            ← 编译好的固件 + 烧录脚本(方式一用)
│  ├─ merged-firmware.bin   整片镜像
│  ├─ flash.ps1             一键烧录
│  └─ merge.ps1             重新生成合并镜像
└─ src/                 ← 完整源码(方式二用,可独立编译的 IDF 工程)
   ├─ main/boards/desk-bot-common/   共用行为层(表情/舵机/校准/head_controller)
   ├─ main/boards/desk-bot-c3/       C3 引脚 + 分区
   ├─ main/boards/desk-bot-s3/       S3 变体
   └─ scripts/build.py               编译入口
```

---

## 常见问题

- **板子反复重启 / 日志出现 BROWNOUT**:舵机电流尖峰导致掉压,请给舵机单独 5V 供电并共地。
- **舵机转反了**:改 `config.h` 里的 `SERVO_PAN_INVERT` / `SERVO_TILT_INVERT`。
- **开机不在中位 / 装臂困难**:双击 BOOT 进零点模式,或调 `SERVO_*_CENTER_DEG`。
- **没有表情脸**:默认按 1.3" SH1106 配置;用 0.96" SSD1306 请把 `config.h` 里 `DISPLAY_SH1106` 设为 0。
- **烧录找不到串口**:C3 原生 USB 会在每次复位后重新枚举 COM 号;`flash.ps1` 会自动重试探测,手动烧录则插拔后重查端口。

---

## 许可证

本项目衍生自 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)(MIT),原始许可证见 [`src/LICENSE`](src/LICENSE)。请在二次分发时保留上游署名与许可证。
