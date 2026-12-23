# desk-bot-c3 非语音版 — 备份

备份时间:2026-12-15
来源分支:`feat/desk-bot-waleng-port`(仓库 `C:\xiaozhi-esp32`)
这份是**刚烧进 C3 板子的那一版**的完整快照:源码 + 编译好的固件 + 重烧脚本。

## 这是什么

小智(xiaozhi-esp32)衍生的桌面云台"机器人头"固件,**非语音版**(没有麦克风/喇叭,
用 `DummyAudioCodec` 占位)。S3 / C3 两个变体共用一套行为代码。本备份针对 **ESP32-C3**。

- 功能:双 SG90 舵机(yaw/pitch)、OLED 自绘表情脸、触摸 + 双 IR 跟随、idle 小动作、
  BOOT 按键(单击配网/对话、双击零点模式、长按进 JT_CAT 校准网页)。
- 已验证:在 C3(QFN32 rev0.4,4MB flash,MAC `00:fb:4a:73:ca:60`,COM14)上
  编译通过并烧录成功。

## 目录结构

```
desk-bot-c3-backup/
├─ README.md                 ← 本文件
├─ src/                      ← 源码(副本,留档用)
│  ├─ boards/
│  │  ├─ desk-bot-common/    ← 共用行为层(表情/舵机/校准/head_controller)
│  │  ├─ desk-bot-c3/        ← C3 引脚 + 分区(config.h / config.json)
│  │  └─ desk-bot-s3/        ← S3 变体(一并留档)
│  ├─ main-patches/          ← 为注册这两个 board 改过的仓库文件(参考)
│  │  ├─ CMakeLists.txt
│  │  └─ Kconfig.projbuild
│  └─ rebuild-c3.ps1         ← 从源码重编 C3 的脚本
└─ firmware/                 ← 编译产物 + 烧录脚本
   ├─ bootloader.bin         @ 0x0
   ├─ partition-table.bin    @ 0x8000
   ├─ ota_data_initial.bin   @ 0xd000
   ├─ xiaozhi.bin            @ 0x10000   (app,~1.7MB)
   ├─ generated_assets.bin   @ 0x300000
   ├─ merged-firmware.bin    ← 以上合并成一个镜像,可整片烧 @ 0x0
   ├─ flasher_args.json      ← 原始编译的 offset/flash 参数
   ├─ flash.ps1              ← 一键重烧(分片)
   └─ merge.ps1             ← 重新生成 merged-firmware.bin
```

## 怎么重新烧(不用重编)

芯片参数:**esp32c3 / dio / 80MHz / 4MB**

### 方式 A:一键脚本(推荐)
```powershell
cd C:\desk-bot-c3-backup\firmware
.\flash.ps1                 # 默认 COM14
.\flash.ps1 -Port COM7      # 换口就加 -Port
```

### 方式 B:合并镜像整片烧
```powershell
python -m esptool --chip esp32c3 -p COM14 -b 921600 write-flash 0x0 merged-firmware.bin
```

> 两种方式都需要能用 `esptool`(脚本会自动 source `C:\Espressif\frameworks\esp-idf-v6.1\export.ps1`;
> IDF 装在别处就改脚本里的路径)。

## 怎么从源码重编

`src/` 只是副本,真正编译在主仓库里进行:
```powershell
C:\desk-bot-c3-backup\src\rebuild-c3.ps1         

