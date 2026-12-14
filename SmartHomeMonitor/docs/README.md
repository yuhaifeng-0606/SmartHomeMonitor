# SmartHomeMonitor · 智能家居监控终端

> 基于野火 i.MX6ULL 与 Qt5 的智能家居监控终端：**视频监控 + 环境监测 + 报警联动 + AI 语音管家 + 微信小程序远程控制**。
> 本文档是**面向读者的上手入口**：讲清楚它是什么、怎么跑起来、怎么配置、怎么用，以及去哪找更细的说明。

---

## 1. 项目简介

SmartHomeMonitor 是一套运行在嵌入式 Linux 开发板上的智能家居监控系统，三端协同：

| 端 | 形态 | 职责 |
|---|---|---|
| **板端**（i.MX6ULL + Qt5） | `/root/SmartHomeMonitor/SmartHomeMonitor`，systemd 开机自启 | 视频采集/录像、传感器采集、报警联动、语音采集与播报、对外数据服务 |
| **PC 端**（Windows + Qt5） | `bin/SmartHomeMonitor.exe` | 同一套代码的桌面形态，作为**远程控制台**与 **AI 推理机**（ASR/LLM/TTS） |
| **微信小程序** | `miniprogram/`（原生小程序 + mqtt.js） | 手机远程查看数据、控制设备、下发配置，经 MQTT 云中转 |

一句话链路：

```text
微信小程序 ──WSS(8084)──▶ EMQX Cloud ──MQTT(8883)──▶ ESP-01S ──UART(115200)──▶ 开发板(i.MX6ULL)
    （手机）                                    （WiFi STA）                 （Qt + net/MqttBridge）
```

---

## 2. 功能特性

| 编号 | 特性 | 说明 |
|---|---|---|
| A | **多路视频监控** | 本地 USB（V4L2）**4 通道框架 + 单路互斥**（受 i.MX6ULL CMA 内存限制，同时只跑一路，切通道自动关其他）；RTSP 网络源分支保留、本期未启用 |
| B | **传感器全量接入 + 报警联动** | DHT11 / 烟雾(MQ-2) / 火焰(KY-026) / 人体红外(HC-SR501) / 雨滴 / 超声波(HC-SR04) / 红外遥控(NEC) / 继电器×3 / 舵机(SG90) / 风扇 / 蜂鸣器 / 数码管(TM1637) / OLED(SSD1306)；阈值判定 + 布防门控 + 联动动作 |
| C | **AI 语音管家**（按住说话） | 按住说话 → ASR(sherpa-onnx paraformer) → LLM(智谱 GLM + Ollama + 规则 三级降级，function calling + ReAct) → 工具控制家居/查询状态 → TTS 播报（可开关、可调音量） |
| D | **微信小程序远程控制** | ESP-01S 走 WiFi + MQTT 云中转（EMQX Cloud），手机端实时数据 + 设备控制 + 报警记录 + 阈值双向同步 |
| E | **存储分级 + 数据同步** | 大文件（录像/抓图）落 PC 共享（NFS）或 U 盘，eMMC 只存 SQLite；板端↔PC 数据经 TCP 行协议同步，账号体系跨端一致 |

---

## 3. 总体架构

```text
┌──────────────┐   WSS/8084    ┌──────────────┐   MQTT/8883   ┌──────────┐  UART/115200  ┌────────────────────┐
│  微信小程序   │ ────────────▶ │  EMQX Cloud   │ ◀──────────── │  ESP-01S  │ ────────────▶ │  开发板 i.MX6ULL     │
└──────────────┘               └──────────────┘               └──────────┘               │  Qt5 + FFmpeg + SQLite │
                                                                                          └─────────┬──────────┘
                                                                  TCP 9500 行协议（同步）             │
                              ┌──────────────┐ ◀───────────────────────────────────────────────────┘
                              │  PC 端（Qt5）  │
                              └──────────────┘
```

分层结构（MVC + 分层，详见 `ARCHITECTURE.md`）：

```text
view（界面，7 页 + 子控件）──▶ controller（编排）──▶ model（业务规则）──▶ data（CRUD/SQLite）
                                     │
                core（配置/日志/存储门面/数据源门面）· video（采集/编码/回放）
                sensor（GPIO/传感器）· ai（语音）· net（同步/MQTT 桥）
```

---

## 4. 目录结构

```text
SmartHomeMonitor/
├── SmartHomeMonitor.pro     # 唯一工程文件
├── main.cpp                 # 启动流程 + 自检命令
├── view/                    # 界面（.ui/.cpp/.h + QSS）
├── controller/              # 编排层（monitor/alarm/voice/...）
├── model/                   # 业务规则（channel/alarm/record/user/...）
├── data/                    # CRUD（sqlite / dbinit）
├── video/                   # 采集/编码/转封装/回放线程
├── core/                    # 配置/日志/存储门面/数据源门面/板端同步服务
├── net/                     # remoteclient / mqttbridge / nas-mount.sh / systemd
├── ai/                      # 语音引擎（ASR/LLM/TTS 客户端）
├── firmware/                # ESP-01S 固件（Arduino）+ 烧录脚本
├── miniprogram/             # 微信小程序（原生 + mqtt.js）
├── tools/                   # NFS 服务端 / 部署 / 排查脚本 / speechd
├── docs/                    # 本目录：全部文档
├── guide/                   # schema.sql / 操作指引
├── lib/  ffmpeglib/  opencvlib/   # 第三方库
└── bin/                     # 可执行文件 + 资源 + 数据库 + 配置
```

---

## 5. 环境依赖

### 5.1 板端（i.MX6ULL）

| 项 | 要求 |
|---|---|
| 系统 | Debian（内核 4.19.35-imx6），linuxfb + tslib（触摸） |
| 开发库 | Qt 5.11.3、FFmpeg 4.x、SQLite3、OpenCV 3.2 |
| 硬件 | 野火 i.MX6ULL 开发板 + 4.3 寸 RGB 电容屏、USB 摄像头、USB 声卡、全量传感器（见 `SENSOR-BRINGUP.md`） |
| 启动 | systemd：`smarthomemonitor.service` + `smarthome-nas.service` |

### 5.2 PC 端（Windows）

| 项 | 要求 |
|---|---|
| 编译 | Qt 5.9.8（MinGW 32 位）+ mingw32-make |
| 运行库 | 部署时 `windeployqt`；需 `Qt5SerialPort.dll`、FFmpeg/SQLite/OpenCV 运行库（已随 `bin/`） |
| AI 推理 | Python 3 + sherpa-onnx + 智谱 GLM Key（`tools/speechd/`） |

### 5.3 微信小程序

| 项 | 要求 |
|---|---|
| 工具 | 微信开发者工具（小程序项目，`libVersion 2.33.0`） |
| 依赖 | `mqtt.min.js` v4.2.1（需手动下载，见 `miniprogram/utils/README.md`） |
| 云 | EMQX Cloud 部署（WSS 8084 / MQTT 8883） |
| 账号 | 微信公众平台注册的小程序 AppID（`miniprogram/project.config.json`） |

### 5.4 物联网硬件

| 项 | 型号 |
|---|---|
| WiFi 模块 | ESP-01S（STA 连热点，固件见 `firmware/esp01s_mqtt_bridge.ino`） |
| 烧录器 | USB 转 TTL（CH340），仅烧录时用 |

---

## 6. 安装与运行

### 6.1 板端

```bash
# 编译（板端原生编译）
cd /root/SmartHomeMonitor && qmake && make -j4
# 部署后由 systemd 管理
systemctl status smarthomemonitor
systemctl status smarthome-nas
# 自检
./SmartHomeMonitor --storage
./SmartHomeMonitor --netinfo
./SmartHomeMonitor --recordtest
```

### 6.2 PC 端

```bash
# 编译（Release）
export PATH="/d/QT5.9.8/5.9.8/mingw53_32/bin:/d/QT5.9.8/Tools/mingw530_32/bin:$PATH"
cd D:/Graduation_project/SmartHomeMonitor
qmake SmartHomeMonitor.pro -spec win32-g++ "CONFIG+=release"
mingw32-make -j4
# 运行（产物在 bin/）
bin/SmartHomeMonitor.exe
```

> Qt Creator 里需把构建配置选 **Release**（Debug 会产出依赖 `Qt5Cored.dll` 的 30MB 可执行文件，导致启动崩溃）。

### 6.3 微信小程序

1. 下载 `mqtt.min.js` v4.2.1 到 `miniprogram/utils/`（见 `miniprogram/utils/README.md`）。
2. 微信开发者工具「导入」`miniprogram/`，`appid` 改成自己的。
3. 进「设置」页填 EMQX Cloud 连接参数（host/port/username/password/devId）。
4. 「保存并连接」→ 回「控制台」看到实时数据即通。

完整端到端流程见 **`微信小程序远程控制-端到端实现流程.md`**。

---

## 7. 配置说明

### 7.1 网络与同步（`bin/config/network.ini`）

```ini
[sync]
host=auto            ; auto=UDP 广播自动发现板端；也可填固定 IP
port=9500            ; TCP 同步端口
listenPort=9500
fallbackHost=192.168.14.99   ; 发现失败时的兜底地址
```

### 7.2 存储落点（`[storage]` 段）

```ini
[storage]
nasRoot=/mnt/nas                 ; 板端 NFS 挂载点
pcHost=192.168.14.51             ; PC 端 NFS 服务地址
pcShare=/nas
nasLocal=D:/Graduation_project/SmartHomeData   ; PC 端本地共享目录（回放映射用）
usbRoot=/media/usb0
force=none                       ; none / nas / usb / local
```

存储分级：`NAS(PC 共享) → U 盘 → 本机(eMMC)`，运行时按 `/proc/mounts` 判定，见 `ARCHITECTURE.md §5.2`。

### 7.3 微信小程序 / MQTT（`miniprogram/config/mqtt.js` + 固件常量）

| 项 | 值 |
|---|---|
| MQTT 主机 | `a17e8e11.ala.cn-shenzhen.emqxsl.cn`（EMQX Cloud 部署专属域名） |
| 端口 | WSS 8084（小程序）/ MQTT TLS 8883（ESP-01S） |
| 认证 | `app/0606`（小程序）、`device/0606`（设备） |
| Topic | `smh/dev001/report`（上行）/ `cmd`（控制）/ `cfg`（配置） |

### 7.4 AI 语音（`tools/speechd/ai.ini`）

- `glm_key`：智谱 GLM API Key。
- 模型默认三级降级：规则意图 → 局域网 Ollama → 智谱 GLM-Flash。

---

## 8. 使用示例

### 8.1 命令行自检

```bash
SmartHomeMonitor --storage      # 打印存储落点 + 写读探针 + RESULT
SmartHomeMonitor --netinfo      # 打印网络配置与板端发现结果
SmartHomeMonitor --recordtest   # 录 6 秒验证视频链路
SmartHomeMonitor --audiotest    # 录 2 秒回放验证音频链路
SmartHomeMonitor --playtest 8   # 按记录 id 回放验证
SmartHomeMonitor --screenshot   # 离屏截图全部页面
```

### 8.2 小程序远程控制

1. 手机打开小程序 →「控制台」查看温湿度/烟雾/火焰/人体/距离/光照/设备状态。
2. 点「灯光/风扇/蜂鸣器/舵机」即时控制；「布防」开关切换安防状态。
3. 「环境检测」页 13 项实时数据；「报警记录」查看/删除；「设置」改阈值下发。

---

## 9. 文档地图

| 文件 | 定位 |
|---|---|
| `README.md`（本文件） | 上手入口 |
| `requirements.md` | 需求文档（编号可验收） |
| `ARCHITECTURE.md` | 系统架构与模块划分（单一事实来源） |
| `整体业务逻辑模块说明.md` | 模块职责边界、调用关系、数据流与交互流程 |
| `DESIGN.md` | 各模块详细设计、线程模型、数据库、接口、AI/多路监控 |
| `SELECTION.md` | 技术选型与开源参考 |
| `SYNC.md` | 板端↔PC 数据同步协议与排查手册 |
| `SENSOR-BRINGUP.md` | 传感器接线与点亮 |
| `微信小程序远程控制-端到端实现流程.md` | 小程序+ESP-01S+MQTT 全链路落地流程 |
| `SmartHomeMonitor-专业名词解释.md` | 技术名词定义与"被追问时怎么说"的口径 |
| `SmartHomeMonitor-演示流程.md` | 现场演示的分步脚本与问答预演 |
| `项目设计方案.md` | 方案总述与分阶段交付计划 |
| `TEST.md` | 测试与验收用例 |
| `PROGRESS.md` | 进度台账与变更记录 |
| `AGENTS.md` | 开发协作规则 |

---

## 10. 已知限制与常见坑

| 项 | 现象 | 处理 |
|---|---|---|
| Qt Creator 构建 | Debug 产出 30MB 可执行文件，缺 `Qt5Cored.dll` 启动崩溃 | 构建配置选 Release |
| `Qt5SerialPort.dll` | 换机部署缺失导致启动卡死 | 随 `bin/` 一起拷贝 |
| SQLite WAL | 只拷主 `.db` 读到旧快照 | 连带 `-wal`/`-shm`；停程序后再改库 |
| ESP-01S 无数据 | 手机热点没开 → 固件连不上 WiFi 一直重启 | 热点保持开启（2.4GHz）；查 `#HB` 心跳 |
| 板端时钟 | `RTC time` 是 1970（无电池/未初始化）、访问不到外网 NTP → 开机时钟偏 5h24m，录像文件名与记录时间全错 | 已加 `TIME` 协议：PC 连上即校时并回写 RTC；**历史记录不回改**，要正确时间需重录 |
| NFS 服务掉线 | 以前靠 `start-nfs.bat` 的窗口，被关掉就脱挂 → 录像落 eMMC、PC 回放全"文件缺失" | `NfsLauncher`：PC 端程序启动即看护 `WinNFSd`（30 秒自愈、CPU 0）。**程序退出则 NFS 停** |
| 删除时 NAS 脱挂 | 板端只删到本机副本，PC 上同名文件成孤儿（DB 无记录） | 删除前确认 `/mnt/nas` 已挂载；发现孤儿按文件名手动清 |
| linuxfb 顶层窗口 | `QDialog`/`QMessageBox` 段错误 | 弹窗全部做成页面内子控件 |
| 光敏方向 | 光越强电压越低（强光 0.066V / 正常 0.711V） | 判定 `lightV < 0.5` 为明亮 |
| 路径含空格/中文 | Qt Creator 构建配置截断、FFmpeg 打开文件失败 | 工程与共享目录一律纯英文、不带空格 |

---

## 11. 关键约束

1. **i.MX6ULL 无 GPU/VPU、无硬件 H.264 编码器**：软件编码 + 528MHz 单核，分辨率/帧率需克制。
2. **RGB LCD 占用大量引脚**：GPIO 不足时用 MCP23017（I2C）扩展。
3. **AI 对话需联网**：LLM 走云端 API；离线唤醒/ASR/TTS 不依赖网络。
4. **传感器型号以野火原理图/实板为准**，未标注型号后续按实板补充。
