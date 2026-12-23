# 瓦楞机器人 原厂固件逆向报告 (lxw-waleng)

逆向对象:物理机内烧录的原厂固件(ESP32-S3)。目的:在无源码情况下还原原厂行为,指导 `desk-bot-s3` / `desk-bot-c3` 移植。

> ⚠️ 本报告与 `C:\waleng_re\` 下的 dump 文件仅供本地分析。固件 NVS 中含该设备的 OTA 凭据/token,属敏感信息,切勿外发。

## 1. 固件身份

| 项 | 值 |
|---|---|
| project_name | `xiaozhi`(瓦楞是小智 fork) |
| App 版本 | **2.2.6** |
| 编译时间 | Nov 3 2026 21:33:59 |
| ESP-IDF | **v5.5.4** |
| 芯片 | ESP32-S3 (QFN56) rev v0.2,16MB flash,8MB PSRAM |
| MAC | f8:5b:1b:8d:4c:3c |
| 设备 UUID | bf1ed740-4b8a-47a6-a1d5-4cf510ccfead |
| 云端 | `wss://api.tenclass.net/xiaozhi/v1/` |

源码树(从 assert 路径还原):板实现在 `./main/boards/lxw-waleng/waleng_board.cc`,显示用 `./main/display/lvgl_display/lvgl_display.cc`,LED 用 `single_led.cc`,音频 `no_audio_codec.cc`。

## 2. 分区表 (16MB)

```
nvs       0x009000  16K     (标定/凭据)
otadata   0x00D000  8K
phy_init  0x00F000  4K
ota_0     0x020000  4032K   (当前运行 app,~3.53MB)
ota_1     0x410000  4032K   (空,未 OTA)
assets    0x800000  8M spiffs (仅 srmodels.bin 唤醒词 + index.json,~284KB)
```

表情图**不在 assets**,是编进 app 的 LVGL 图(日志:"Assets partition is disabled for board")。

## 3. 板级架构 (`WalengBoard : WifiBoard`)

从符号表 lambda guard 还原的方法:
`InitializeDisplayI2c` · `InitializeSsd1306Display` · `InitializeServos` · `SetServoAngle(int,int)` ·
`InitializeButtons` · `InitializeBehavior` · `InitEmotionActions` · `InitializeCalibrationWeb` · `InitializeTools`
· 伴生类 `WalengDisplay`(LVGL)、`WalengWeb`(标定网页)。

## 4. 硬件引脚与参数(反汇编确认)

### 舵机 (`InitializeServos` @ 0x4201f8b4)
| 项 | 值 | 证据 |
|---|---|---|
| **yaw 舵机** | **GPIO 38**,LEDC 通道 0 | 通道配置循环 `local_34[0]=0x26` |
| **pitch 舵机** | **GPIO 39**,LEDC 通道 1 | `local_34[1]=0x27` |
| LEDC 分辨率 | **12-bit** (4096) | 定时器 config `duty_resolution=0xc` |
| 频率 | **50 Hz** | `freq_hz=0x32` |
| 定时器/模式 | Timer 1 / LOW_SPEED | `timer_num=1` |
| 开机动作 | `SetServoAngle(90,90)` 归中 | 初始化末尾调用 |

**脉宽公式** (`SetServoAngle` @ 0x4201f7f4):`duty = 102 + round(angle/180 × 410)`
→ 12-bit@50Hz 下 **0°=0.5ms,90°≈1.5ms,180°=2.5ms**(`0x66`=102=0.5ms,span `410`=2.0ms)。
角度语义:**yaw 0=左 / 90=中 / 180=右;pitch 0=低头 / 90=中 / 180=抬头**。
先夹到 [min,max] 标定范围,再夹到 [0,180]。

### OLED (`InitializeDisplayI2c`)
- I2C master bus:**SDA=GPIO 9,SCL=GPIO 10**,glitch_ignore=7,内部上拉开。
- 面板:**SH1106** 128×64 单色(`esp_lcd_new_panel_sh1106`),`invert_color=false`。
- 另有 GPIO 14 在显示初始化时被配置为输出并拉低(疑似 OLED 复位/电源使能)。

### 传感器 / 头部控制子对象 (`FUN_4201f0e4`)
构造时传入 **GPIO 11, 12, 13** 三个引脚(IR 左 / IR 右 / 触摸的三元组),并自带与板一致的标定(center 90 / min 20 / max 160)。
> 三个引脚的**确切角色顺序**(谁是 IR-左/右/触摸)尚需再做一次定点反汇编确认;当前仅确定是这 3 个 GPIO。

## 5. 标定 (`InitializeCalibrationWeb` → `WalengWeb`)

- 热点标定网页,接口 `POST /api/calibration`,实时读 `touch / ir_left / ir_right` 传感器状态。
- 6 个参数,存 NVS 命名空间 `waleng_robot`(键 `yaw_center / yaw_min / yaw_max / pitch_center / pitch_min / pitch_max`)。
- **默认值**(构造函数硬编码,也是网页 JS 默认):`center 90/90,min 20,max 160`(两轴)。
- 本机 NVS 现状:`waleng_robot` 命名空间**未保存**自定义标定 → 跑默认值。`cal_data` blob(命名空间 3)是另一套传感器/射频校准,与舵机无关。

## 6. MCP 工具 (`InitializeTools`)

| 工具 | 说明 |
|---|---|
| `self.waleng_robot.set_servo` | yaw 0=左/90=中/180=右,pitch 0=低头/90=中/180=抬头,夹到标定范围,**平滑移动** |
| `self.waleng_robot.center_servo` | 平滑回到标定中心 |
| `self.waleng_robot.get_servo` | 读当前 yaw/pitch |

平滑算法 (`FUN_4201f9c0`):每步 ±2°、`SetServoAngle` 后延时 5ms,逼近目标。
情绪驱动动作:收到情绪 → 起 `emo_action` 任务(0x1000 栈)驱动舵机。
MCP serverInfo 名 = `lxw-waleng`,还注册了小智通用工具全集(system_info / reboot / upgrade / screen.* / audio_speaker.set_volume / camera.take_photo 等)。

## 7. 表情 —— 程序化画脸(非图像、非字形)

**修正结论**:机器人那张脸是 `WalengDisplay` 在 **lv_canvas 上用图元程序化画的**(眼睛矩形/弧线 + 瞳孔 + 嘴),**不是位图、不是字体字形**。`waleng_*` 情绪名映射的是**画脸 ID**,不是 glyph。

**完整链路**(`RobotBehavior` 循环 `0x4201f194` → `SetEmotion(名字)` → 画脸 `FUN_42021394(ID)`):

传感器(`param_1[0]`=触摸 GPIO11,`[1]`=IR-A GPIO12,`[2]`=IR-B GPIO13)→ 情绪索引 → 名字 → 画 ID:

| 触发 | 情绪名 | 画 ID | 画法(`FUN_42021394`) |
|---|---|---|---|
| 默认(无 IR 无触摸) | `waleng_smile` | 1 | 两只睁开的眼(矩形),无瞳偏移 |
| 摸头(触摸) | `waleng_happy` | 2 | 弯眼(弧线)+ 嘴,开心 |
| IR-A 触发 | `waleng_look_left` | 3 | 瞳孔左移(offset −4) |
| IR-B 触发 | `waleng_look_right` | 4 | 瞳孔右移(offset +4) |
| (眨眼/说话) | — | 5 / 6 | 眼 + 嘴动画(`0x100` 翻转眨眼) |

**原厂脸的精确几何**(128×64 OLED):左眼中心 **x=42**,右眼 **x=86**,眼 **y=30**,眼框 **10×14**;嘴 **x=64**;瞳孔看向偏移 **±4**。
→ 与我们 `face.cc`(kLeftEyeCx=42/kRightEyeCx=86/kEyeCy=30/kMouthCx=64/kPupilShift=4)**几乎逐像素一致**。

同时还有一套**标准图标/emoji 位图字体**(bpp1,~30px,135 字形,码点散布 E04x/E1xx/E3xx/F1xx/F5xx),用于状态栏图标和标准聊天情绪 —— 与机器人自绘的脸无关。已提取为 PNG:
- WalengDisplay 装了 3 个字体:CJK 文本(bpp4,行高20)、一个文本字体(bpp4,行高19)、**表情/图标字体(bpp1,行高31,~30px)**。
- 表情字体在 `0x3c21db2c`:glyph_bitmap=`0x3c21e4ec`,glyph_dsc=`0x3c21dc6c`,**135 个字形**,码点从 **U+E04B** 起。
- glyph_dsc 结构:`[bitmap_index u32][adv_w u32][box_w u16][box_h u16][ofs_x s16][ofs_y s16]`,1bpp 连续位打包。
- 这 135 个字形 = 情绪脸 + UI/状态/天气图标合体(类 font_awesome)。情绪脸含:惊讶/难过/微笑/震惊/委屈/睡觉/开心/眯眼笑/斜眼看(左右)/鬼脸/大笑/酷/生气/瞪眼/笑眼/亲亲/龇牙/面无表情/脸红 等。
- `RobotBehavior` 用情绪名(`waleng_look_left/right`、`waleng_smile`、`waleng_happy`)经 `SetEmotion` → EmojiCollection(name→U+E04x 码点)→ 取对应字形渲染。

**已全部提取为 PNG**:`C:\waleng_re\emoji\`(135 个 `glyph_NNN_uXXXX_WxH.png` + `_contact_sheet.png` 总览 + `index.txt`)。

## 8. 与我们移植版 (desk-bot-s3) 的对照

| 项 | 原厂 S3 | 我们 desk-bot-s3 | 结论 |
|---|---|---|---|
| yaw/pitch 引脚 | 38 / 39 | 38 / 39 | ✓ 一致 |
| OLED SDA/SCL | 9 / 10 | 9 / 10 | ✓ 一致 |
| 面板 | SH1106 | SH1106 | ✓ 一致 |
| LEDC | 12-bit/50Hz/0.5–2.5ms | 500–2500µs/50Hz | ✓ 等价 |
| 默认标定 | 90/20/160 | (我们用 90 中点) | ✓ 兼容 |
| IR/触摸引脚 | 11/12/13 三元组 | 我们:touch 11, IR 12/13 | ⚠️ 需核对角色顺序 |
| 表情 | LVGL 图 | 我们自绘图元(椭圆眼+眼球等) | 实现不同,行为对齐 |

## 9. 产物位置 (`C:\waleng_re\`)

| 文件 | 说明 |
|---|---|
| `waleng_s3_full_16mb.bin` | 整片 16MB flash 完整备份(原始固件,可回烧) |
| `waleng_app.elf` | 由 app 各段按加载地址重建的 Xtensa ELF(Ghidra 输入) |
| `all_decomp.c` | Ghidra 12.2 无头全量反编译 C 伪代码(10102 函数,10085 成功) |
| `part_nvs.bin` | NVS 分区(含标定与凭据,勿外发) |
| `partition_table.bin` | 原始分区表 |

## 10. 可选后续

- 定点反汇编确认 IR-左/右/触摸 三引脚角色顺序。
- 从 app rodata 提取 4 张原厂 LVGL 表情图(`waleng_*`)。
- 重建完整标定网页 HTML(片段已在 `all_decomp.c` 的 DROM 字符串中)。
