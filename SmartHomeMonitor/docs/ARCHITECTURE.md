# 系统架构与模块划分（ARCHITECTURE）

> 单一事实来源：目录结构、模块职责、依赖方向、技术栈、选型落地差距。
> 任何结构变更**先更新本文档**；AI 动手前先读本文档，不凭记忆猜结构。
> 现状截至 2026-12-01（P0 阶段）。

---

## 1. 分层架构（MVC + 分层，参考 某开源平台）

```text
┌─────────────────────────────────────────────────────────────┐
│  view（视图层）     只显示，不碰 SQL/设备                    │
│  主控 / 实时监控 / 录像回放 / 报警 / 环境监测 / 语音 / 设置   │
└──────────────▲──────────────────────────┬──────────────────┘
               │ 信号（数据/刷新）          │ 意图（按钮点击）
┌──────────────┴──────────────────────────▼──────────────────┐
│  controller（编排层）  把意图翻译成一次业务/DB 操作          │
│  Monitor / Sensor / Alarm(LinkageEngine) / Voice / AiAgent   │
└──────────────▲──────────────────────────┬──────────────────┘
               │                           │ SQL / 设备读写
┌──────────────┴──────────┐   ┌────────────▼─────────────────┐
│  model（业务规则层）      │   │  data（CRUD 层）              │
│  MonitorChannel / Sensor │   │  SqliteDb / DbInit（不建表）  │
│  Alarm / User / Config   │   └──────────────────────────────┘
└──────────────────────────┘
               横向支撑层（core / video / sensor / ai / net，见 §3）
```

依赖方向：`view → controller → model/data`，禁止反向依赖；横向支撑层（video/sensor/ai/net）被 controller 调用，不依赖 view。

## 2. 模块划分（按实际落地，9 个子系统）

| 子系统 | 目录/类 | 职责 | 对应需求 |
|---|---|---|---|
| 界面层 | `view/` | 7 个页面 + 子控件面板（MsgBox/RangeDialog/注册面板）+ QSS | F1 |
| 视频监控 | `video/` | 采集/编码/封装/回放线程（4 通道框架，**单路互斥**） | F2/F5 |
| 传感器接入 | `core/SensorBus` + `core/SensorHub` | 寄存器级 GPIO（mmap）+ 软 I2C/ADS1115/DHT11/HC-SR04/HC-SR501/红外 NEC/SSD1306/TM1637；200ms 采集线程 | F3 |
| 报警联动 | `controller/AlarmController` | 边沿触发 → `t_alarm` + 蜂鸣器短鸣 + 可选继电器脉冲 | F4 |
| AI 语音 | `ai/SpeechEngine` + `tools/speechd/` | 按住说话 → ASR/LLM/TTS/工具（sherpa-onnx + 智谱 GLM，三级降级） | F6 |
| 数据层 | `data/` + `model/` | SQLite CRUD + 业务规则（`UserModel::add/addMd5`、`AlarmModel`、`RecordModel`） | F5.2 |
| 跨端同步 | `core/SyncServer` + `net/RemoteClient` + `core/DataSource` | TCP 9500 行协议；`DataSource` 门面自动判本机/远程 | F7 |
| 小程序桥 | `net/MqttBridge` | UART2 115200 + ESP-01S + EMQX Cloud；上下行 JSON | F7 |
| 通用支撑 | `core/` + `net/` | 配置（SettingUtil/NetConfig）/日志/自检/存储门面（StoragePath）/音频（AudioLink） | F7 |

## 3. 目录结构（实际，随开发落地）

```text
SmartHomeMonitor/
├── SmartHomeMonitor.pro     # 唯一 .pro，只由整合者改
├── main.cpp                 # 启动流程
├── app/                     # 应用组装（可选）
├── view/                    # 界面（.cpp/.h/.ui/.qss）
├── controller/              # 编排：monitor/sensor/alarm/voice/aiagent/user
├── model/                   # 业务规则：channel/sensor/alarm/user/config
├── data/                    # CRUD：sqlitedb.cpp / dbinit.cpp
├── video/                   # capturethread/encodertoh264/tranceToDest/playbackthread/framesource
├── sensor/                  # gpiomanager/dht11/sr501/ultrasonic/raindrop/sound/smoke/flame/sg90/relay/buzzer/fan/tm1637/oled/irrecv
├── ai/                      # wakeword/asr/tts/llmclient/agentbrain/toolregistry/memory
├── core/                    # appcontext/config/logutil/md5util/global.h + sensorbus/sensorhub(硬件) + netconfig(地址端口) + storagepath(存储落点 NAS→U盘→本机) + datasource(数据源门面) + syncprotocol/syncserver(板端对外服务)
├── net/                     # remoteclient(PC 端连板子) / nas-mount.sh(板端挂 PC 共享) / systemd/(开机挂载单元) / mqttbridge(ESP-01S UART↔MQTT 微信小程序)
├── tools/nfs/               # PC 端 NFS 服务端：WinNFSd.exe + start-nfs.bat + nfs-run.bat（DESIGN §3.6 的共享端）
├── lib/                     # sqlite3.h/.lib（进 git）
├── ffmpeglib/ opencvlib/    # 第三方库（大，不进 git）
├── docs/                    # 本文档 + DESIGN + SELECTION
├── bin/                     # 可执行 + 资源 + 数据库
├── miniprogram/             # 微信小程序远程控制端（原生小程序 + mqtt.js）
└── guide/                   # schema.sql / 操作指引
```

## 4. 技术栈选型与落地差距

| 层 | 约定选型 | 落地情况 |
|---|---|---|
| UI | Qt 5（5.9.8/5.12.x）Widgets + linuxfb + tslib | ✅ PC 端 9 个 `.ui` + 全局 QSS 编译通过；板载 linuxfb/tslib 待部署 |
| 视频 | FFmpeg + V4L2（采集解码 + MJPG 直存 MKV，不重编码 H.264） | ✅ 采集/显示/录像直存/回放四件套已落地；板端实测 MJPG→MKV 30 帧全解码 |
| 存储 | SQLite3（原生 C 接口，小数据存 eMMC）+ 大文件走电脑端 NFS/U 盘 | ✅ guide/schema.sql 建 12 表 + 种子，MySqlite/DbInit 落地 |
| 视觉 | OpenCV 3.2（人脸检测 Haar + 识别 LBPH，登录增强） | ✅ 板端 `libopencv-dev`+`contrib-dev` 已装，`core/FaceLogin` 已落地 |
| 传感器 | mmap 直操作 GPIO 寄存器 + 软件 I2C（bit-bang） | ✅ `core/SensorBus`+`core/SensorHub` 已落地，环境页实时数据 + 设备控制按钮 |
| 报警联动 | 采样 → 阈值判定 → 报警表 + 蜂鸣器/继电器动作 | ✅ `AlarmController::evaluate` 已落地，阈值入 `t_setting`，布防门控 |
| 唤醒/ASR/TTS | sherpa-onnx（离线 KWS/ASR/VITS） | 🔵 板端 `AudioLink` 采集/放音 + 协议音频帧已通；ASR/TTS 走 PC 端（板端 RTF 1.9 不离线，见 DESIGN §6.8） |
| LLM | 智谱 GLM-Flash（免费，OpenAI 兼容，可换硅基流动/DeepSeek） | 🔵 ReAct 工具调用已落 `tools/speechd/speechd.py`，key 待填 `ai.ini` |
| 板端↔PC 同步 | QTcpSocket 行式 JSON（TCP 9500）+ UDP 9501 广播发现 | ✅ 板端 `SyncServer` / PC `RemoteClient` / `DataSource` 门面已落地，协议实测通，地址端口走 `config/network.ini` |
| 网络 | ESP-01S（STA 连 WiFi）+ MQTT 云中转，微信小程序远程查看/控制/配置升级 | 🔵 ESP-01S 固件已通，`net/MqttBridge` 完成 |
| 配置/密钥 | `config.ini` + `.env`，不提交不打印 | ⏳ 未建（t_setting 表已备） |
| 交叉编译 | arm-linux-gnueabihf 工具链 | 🔵 A1 板上原生编译已通（Qt 5.11.3 + FFmpeg + SQLite）；A2 交叉编译未做，作后续优化 |

> 约定 vs 实际分开写；差距写「未落地」，不假装完成。

## 5. 依赖方向与关键状态机

- **单例**：AppContext（会话+权限）、LinkageEngine（联动）、MonitorController、SensorController、AiAgentController。
- **状态机 1（采集线程）**：`init → run(采集→编码→写文件) → stop`，`volatile bool m_stop` 实例独立（多路互不干扰）。
- **状态机 2（AI 对话）**：`idle → wake(唤醒) → listening(ASR) → thinking(LLM/ReAct) → speaking(TTS) → idle`。
- **状态机 3（布防）**：`armed/disarmed` 由总开关 + 时段共同决定。
- **状态机 4（板端↔PC 同步）**：`断开 → 连接中 → 已连接(补差量) → 已连接(收推送) → 断开(3s 后重连)`。

## 5.1 数据源门面（板端 ↔ PC 端）

同一份代码要跑在两种机器上，**视图层不允许直接依赖 `SensorHub`**：

```
                 ┌──────────────────────────────────────┐
  DashboardView  │                                      │
  EnvView        │   DataSource（门面，唯一出口）        │
  AlarmView  ────┤     sampleReady / setPin / servo      │
  SettingView    │                                      │
                 └───┬──────────────────────┬───────────┘
                     │ 本机模式(GPIO 可用)   │ 远程模式(PC)
                     ▼                      ▼
              SensorHub(采集线程)      RemoteClient(TCP 客户端)
                     │                      │
              SyncServer(TCP 服务) ←─── 板端 9500 ───→ PC
```

- 模式判据是 `SensorBus::init()` 的返回值（能不能打开 `/dev/mem`），不是平台名。
- 极性翻译（蜂鸣器低触发 vs 其它高有效）只做一次，在 `DataSource::setPin()`。
- 详细协议与排查手册见 **`docs/SYNC.md`**。

## 5.2 存储落点门面（大文件不落 eMMC）

和 `DataSource` 一样，视图/采集线程**不允许自己拼路径**，一律走 `StoragePath`：

```
  SurveillanceThread        PlaybackView            SettingView
  （录像文件路径）          （回放打开哪个文件）      （显示默认目录）
        │                        │                      │
        └────────────┬───────────┴──────────────────────┘
                     ▼
              StoragePath（唯一出口：recordDir / snapshotDir / localize）
                     │
        ┌────────────┼─────────────┐
        ▼            ▼             ▼
   NAS  /mnt/nas   U 盘 /media/*   本机 <exe>
   （PC 共享目录）  （无网络环境）    （兜底，会警告写 eMMC）
```

- 判定只读 `/proc/mounts`，**不 stat/写目标目录**（NFS 掉线时那些调用会把 GUI 冻住）。
- 板端 PC 的地址来自 `SyncServer::tryMountPcShare()` 写的 `/run/smarthome/pc.ip`，
  另有 60 秒看门狗自动重挂；详见 **`docs/DESIGN.md` §3.6**。
- 回放侧 `localize()` 把板端路径 `/mnt/nas/record/x.mkv` 映射成 PC 本机
  `D:/Graduation_project/SmartHomeData/record/x.mkv`，**零拷贝直接播**。

## 6. 红线（结构层面）

- 全工程**只有一个 .pro**；新增文件由整合者统一加进 SOURCES/HEADERS。
- 路径/目录**纯英文**（OpenCV/FFmpeg 窄字符接口）。
- 只改清单内文件；结构变更先改本文件。
