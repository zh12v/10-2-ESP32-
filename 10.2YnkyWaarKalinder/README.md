# YnkyWaarKalinder — 10.2 寸四色墨水屏日历天气时钟

> 主控 ESP32-WROOM-32D + 10.2" 960×640 黑/白/红/黄四色墨水屏，Arduino IDE 开发。
> 常亮显示：月历（含农历/节气/节日）+ 心知天气实况 + 3 天预报 + 5 项生活指数。

![实物图](外壳/实物图.jpg)

## 功能特性

- **月历**：当月日历网格，标注今天、周末、农历、节气、节日
- **天气实况**：昼/夜天气（图标+文字）、气温、室内外温湿度、风向风力
- **3 天预报**：白天/晚间天气、最高/最低温度、风向风速
- **生活指数**：穿衣、紫外线、旅游、感冒、运动（5 项）
- **联网**：WiFi + NTP 校时（阿里云），DS3231 RTC 掉电走时、自动校准
- **串口配置**：免重新烧录即可改 WiFi / 心知天气 Key / 城市 / 刷新间隔
- **低功耗**：墨水屏断电保持画面，轻睡眠（~0.8mA）+ 定时 / K3 按键 / 串口唤醒
- **城市配置**：内置国标 9 位城市编码表（详见[城市编码说明.md](城市编码说明.md)）

## 硬件清单

| 部件 | 规格 |
|---|---|
| 主控 | ESP32-WROOM-32D（4MB Flash，无 PSRAM） |
| 屏幕 | 10.2 寸四色墨水屏 960×640（SPI，全刷约 27s，无局刷） |
| RTC | DS3231MZ（I2C，掉电保持时间） |
| 温湿度 | SHT30（I2C，室内温湿度） |
| 其他 | 蜂鸣器、K1~K3 按键、LED_R/LED_G、SD 卡槽（预留） |
| 供电 | 锂电池（单 USB 无法供电） |

引脚分配、内存约束、工作流程等详见[项目说明.md](项目说明.md)。

## 编译烧录

1. 安装 [Arduino IDE 2.x](https://www.arduino.cc/en/software)，Boards Manager 安装 **esp32 by Espressif**
2. 开发板选 **ESP32 Dev Module**，上传速度 921600
3. 用 Arduino IDE 打开 `YnkyWaarKalinder/YnkyWaarKalinder.ino`（屏幕驱动等在 `src/` 随工程提供，无需额外装库）
4. 连接设备，编译上传即可

## 快速上手（串口配置）

串口 **115200, 8N1**，指令以 `!` 或回车结尾（完整指令见[串口指令说明.md](串口指令说明.md)）：

```
SSID=你的WiFi!         ← 设置 WiFi 名称
PASS=你的密码!         ← 设置 WiFi 密码
KEY=心知天气私钥!      ← 设置 API Key（心知天气控制台获取）
CITY=101180701!        ← 设置城市（国标9位编码，自动保存）
SAVE!                  ← 保存配置到 NVS
RFSH!                  ← 立即刷新屏幕验证
```

配置完成后设备按刷新间隔（默认 30 分钟）自动联网更新，平时轻睡眠。

## 目录结构

```
10.2YnkyWaarKalinder/
├── YnkyWaarKalinder/            Arduino 工程
│   ├── YnkyWaarKalinder.ino     主程序
│   └── src/                     屏幕驱动 / 绘图 / 字库 / 天气图标
├── 外壳/                        3D 打印外壳 (STL/STP) + 实物图 + 组装图
├── YnkyWaarKalinderV1直接烧录固件文件.rar   预编译固件（免编译直接烧录）
├── 项目说明.md                  硬件方案 / 布局 / 工作流程 / 串口设计
├── 串口指令说明.md              串口指令手册
└── 城市编码说明.md              城市编码表
```

> 不想装 Arduino IDE？解压 `YnkyWaarKalinderV1直接烧录固件文件.rar`，按其中说明用 [flash_download_tool](https://www.espressif.com/en/support/download/other-tools) 直接烧录即可。

## 外壳

`外壳/` 目录提供 3D 打印模型（`102外壳.stl`）与 STEP 文件，组装示意见 `外壳/组装图.png`。

![组装图](外壳/组装图.png)

## 数据来源与致谢

- 天气数据：[心知天气](https://www.seniverse.com/)（免费版，每天 1000 次配额）
- 屏幕驱动：基于[微雪 Waveshare](https://www.waveshare.net/) 10.2 寸四色墨水屏官方示例移植
- NTP：`ntp.aliyun.com`

## 许可

仅供学习交流使用。
