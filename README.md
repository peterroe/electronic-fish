# 电子小鱼 · Electronic Fish

面向 **Waveshare ESP32-S3-Touch-AMOLED-2.16** 的离线桌面鱼缸固件。鱼群的游动和触屏交互实时渲染，喂养、繁殖和健康状态按板载 RTC 的日历时间推进。鱼群、家谱和事件日志持久化到 TF 卡，运行不依赖网络或外部服务。

<img src="docs/aquarium-photo.jpg" width="560" alt="电子小鱼固件运行实拍：三条像素鱼显示在 Waveshare AMOLED 屏幕上">

## 硬件与构建

需要上述型号的开发板、FAT 格式的 TF 卡和支持数据传输的 USB 线。固件使用 PlatformIO 和 Arduino-ESP32；板级引脚见 [board_config.h](src/board_config.h)，工具链和库版本见 [platformio.ini](platformio.ini)。

在仓库根目录用 Python 3.12 创建环境并构建：

```bash
python3.12 -m venv .pio-venv
source .pio-venv/bin/activate
python -m pip install platformio pyyaml pyserial
pio run
pio run -t upload
```

Windows PowerShell 下，前两行替换为 `py -3.12 -m venv .pio-venv` 和 `.\.pio-venv\Scripts\Activate.ps1`。可用 `pio device list` 查询端口，上传时用 `--upload-port` 指定设备。刷机会替换板上的程序，固件不会格式化 TF 卡。

首次启动或界面显示「待校时」时，通过 USB 串口写入电脑时间。仅插上 USB 不会触发校时：

```bash
python tools/sync_aquarium_clock.py --port /dev/cu.usbmodem11201
```

将示例端口替换为实际端口，例如 Windows 上的 `COM3`。脚本返回 `Aquarium clock synchronized` 后，空缸可从屏幕领养三条成鱼，领养当天视为已喂养。

## 交互与模拟规则

**KEY** 投喂，熄屏时同时唤醒显示；**BOOT** 切换屏幕状态。触摸水面会产生涟漪，触摸个体可查看性别、年龄、性格、健康与家谱，也可选择昵称。顶部栏提供事件日志入口，约 5 秒后自动隐藏，投喂不会唤出它。自定义昵称可通过 [USB 取名脚本](tools/name_aquarium_fish.py) 写入。

模拟以北京时间（UTC+08:00）为准。午夜更新照料记录与健康，中午检查配对进度，20:00 检查饥饿后果。只要 RTC 有效，重启后会补算关机期间经过的时间节点；存储或时钟不可用时暂停结算。

| 机制 | 当前规则 |
| --- | --- |
| 喂养 | 每天首次投喂记录一次照料。重复投喂仍会生成饲料动画，但不会累计照料次数；记录不取决于鱼是否追到饲料。 |
| 饥饿 | 漏喂后可在次日 20:00 前补喂。若到检查时仍未喂养，连续漏喂一天有概率失去一条鱼，两天会失去一条，三天会失去剩余个体。 |
| 性格 | 胆大、胆小和恋家影响追食与涟漪反应。恋家个体偏向一侧水草，饥饿时会扩大觅食范围。性格由鱼缸种子和个体编号确定，重启不会重抽。 |
| 繁殖与生长 | 连续照料至少两天、存在符合条件的雌雄成鱼且未达到 8 条上限时才会配对。配对约三天后可产下一条幼鱼；幼鱼约第七天记录初显色，第十四天成年。 |
| 配色遗传 | 底色和尾纹通常分别继承自双亲；有不同色可混合时约 8% 出现混色，另有约 2% 出现双亲都没有的新色。两类配色都可遗传。 |
| 健康与寿命 | 生病、恢复和病情恶化的概率取决于年龄与照料情况。持续喂养时的模拟寿命中位数约为一年，无固定死期；日志区分病逝与饥饿死亡。 |

## 固件架构

渲染和交互由 Arduino 主循环处理。场景生成 240 × 240 的 RGB565 画面，按前后帧找出变化区块，合并相邻区块，再以 2 倍尺寸写入 480 × 480 面板。目标帧率为 60 FPS，实际帧率取决于画面变化量和屏幕传输耗时。

RTC、模拟推进和 TF 卡 I/O 由独立的 FreeRTOS 任务处理。主循环通过队列发送操作，后台任务回传最新状态快照。游动、涟漪和饲料粒子属于显示状态；鱼群与养成进度由后台任务持久化。

| 模块 | 职责 |
| --- | --- |
| [main.cpp](src/aquarium/main.cpp)、[scene.cpp](src/aquarium/scene.cpp)、[aquarium_ui.cpp](src/aquarium/aquarium_ui.cpp) | 板级初始化、输入、像素渲染和触屏界面 |
| [life.cpp](src/aquarium/life.cpp) | 按日历时间推进养成状态，生成出生、改名和死亡等事件 |
| [keeper.cpp](src/aquarium/keeper.cpp) | 后台任务、RTC 校验、指令处理与存档调度 |
| [journal.cpp](src/aquarium/journal.cpp)、[backup.cpp](src/aquarium/backup.cpp) | 存档编码、校验、恢复与备份轮换 |
| [power_policy.h](src/aquarium/power_policy.h) | 亮度、待机与低电量关机条件 |

## 持久化与电源管理

主存档为 TF 卡上的 `aquarium/tank.afq`。每条记录包含鱼缸状态、该次提交的事件和 CRC；写入后同步并回读校验。读取时可从末尾不完整记录恢复到最近一次有效提交，不会静默跳过中间损坏的记录。

`aquarium/backups/` 保存完整存档副本，按北京时间保留最近最多七个有更新的日期，每天保留最新一份。副本写入并校验后才发布和轮换。迁移到运行兼容固件的设备时可直接移卡，新设备仍需校时。恢复备份时，先关机取卡并另存整个 `aquarium` 目录，再将选中的 `.afq` 副本复制到 `aquarium/tank.afq`。同卡轮换不能替代异地备份。

电池供电时，亮屏无操作约 15 秒会调暗；手动熄屏后可进入轻睡眠，由按键或定时器唤醒。连续三次读数不高于 5% 时，固件等待存档任务空闲再请求 PMIC 关机，尽可能保留 RTC 供电。保时续航未实测，电池耗尽后可能需要重新校时。

## 调试与测试

USB 串口速率为 **115200**。发送单字符 `?` 可读取帧数、渲染耗时、RTC、存储、备份和睡眠状态；发送 `TEST SD` 加换行会在时钟与卡就绪时通过临时文件验证存储，不会修改主存档。

[CI](.github/workflows/ci.yml) 编译 ESP32-S3 固件，并用宿主机 C++17 测试交互与动画、养成与日志、备份轮换与不完整写入恢复。无需开发板即可复用 CI 中的测试命令。

## 许可证

源码采用 [MIT 许可证](LICENSE)。第三方依赖和字体授权见 [第三方声明](THIRD_PARTY_NOTICES.md)。
