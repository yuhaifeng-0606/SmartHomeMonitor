# SmartHomeMonitor · 智能家居监控终端

基于野火 i.MX6ULL 与 Qt5 的智能家居监控终端，三端协同：**板端（视频监控 + 环境监测 + 报警联动）· PC 端（AI 语音管家）· 微信小程序（远程控制）**。

- **多路视频监控**：USB(V4L2) 采集 + FFmpeg 编码/封装/回放，4 通道框架、单路互斥（受板端 CMA 内存限制）
- **传感器全量接入 + 报警联动**：DHT11 / 烟雾 / 火焰 / 人体红外 / 雨滴 / 超声波 / 红外遥控(NEC) / 继电器 / 舵机 / 蜂鸣器 / 数码管(TM1637) / OLED(SSD1306)，阈值判定 + 布防门控 + 联动动作
- **AI 语音管家**：按住说话 → ASR(sherpa-onnx) → LLM(智谱 GLM + Ollama + 规则 三级降级) → 工具控制家居 / 查询状态 → TTS 播报
- **微信小程序远程控制**：ESP-01S(WiFi) + EMQX Cloud(MQTT) 中转，实时数据 / 设备控制 / 报警记录 / 阈值双向同步
- **存储分级 + 数据同步**：大文件落 NFS/U 盘，eMMC 只存 SQLite；板端↔PC 经 TCP 行协议同步，账号体系跨端一致

## 目录

```text
SmartHomeMonitor/
├── SmartHomeMonitor.pro     # 唯一工程文件
├── main.cpp                 # 启动流程 + 自检命令
├── view/                    # 界面（.ui/.cpp/.h + QSS）
├── controller/              # 编排层
├── model/                   # 业务规则
├── data/                    # CRUD（SQLite / 建表）
├── video/                   # 采集 / 编码 / 转封装 / 回放线程
├── core/                    # 配置 / 日志 / 存储门面 / 传感器总线 / 跨端同步
├── net/                     # 远程客户端 / MQTT 桥 / NFS 挂载 / systemd
├── ai/                      # 语音引擎（ASR / LLM / TTS 客户端）
├── firmware/                # ESP-01S 固件（Arduino）+ 烧录脚本
├── miniprogram/             # 微信小程序（原生 + mqtt.js）
├── tools/                   # 部署 / 排查 / 板端传感器驱动测试脚本
└── docs/                    # 架构、设计、测试等全部文档
```

**上手入口与完整文档**：见 [`SmartHomeMonitor/docs/README.md`](SmartHomeMonitor/docs/README.md)。

## 环境与三方依赖

- Qt 5.9.8（MinGW 32 位，桌面端）/ 板端 Qt5 交叉编译（i.MX6ULL）
- FFmpeg、OpenCV、SQLite3 —— 均为二进制本地放置，不入库（见 `docs/README.md` 的三方库说明）
- ESP-01S 需 Arduino 环境烧录 `firmware/`；微信小程序用微信开发者工具打开 `miniprogram/`
- AI 语音依赖 sherpa-onnx 运行时与模型，本地准备（见 `ai/` 与 `tools/speechd/`）

> 本仓库只保留源码、配置、脚本与文档；可执行程序、DLL、语音模型、板端 SDK 等大体积文件均不入库。
