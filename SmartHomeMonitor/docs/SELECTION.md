# 技术选型与开源参考（SELECTION）

> 选型对比 + 已检索开源项目的分析与可借鉴点。检索平台：GitHub / Gitee / CSDN / 知乎 / 社区论坛（2026-12-01）。

---

## 1. 关键选型对比

### 1.1 离线语音方案（唤醒 + ASR + TTS）

| 方案 | 离线唤醒 | 离线 ASR | 离线 TTS | 中文效果 | ARM 性能 | 上手成本 | 结论 |
|---|---|---|---|---|---|---|---|
| **sherpa-onnx** | ✅ KWS | ✅ | ✅ VITS | 好 | 流畅 | 低 | ✅ **采用** |
| Vosk | ✅ | ✅ | ❌ | 中 | 流畅 | 低 | 缺 TTS，需另接 |
| whisper.cpp | ❌ | ✅(慢) | ❌ | 不错 | 偏慢 | 中 | 非实时，弃 |
| PaddleSpeech | ✅ | ✅ | ✅ | 好 | 依赖重 | 高 | ARM 部署折腾，弃 |

### 1.2 LLM 模型服务（免费云模型 + 三级降级，2026-12-02 更新）

> **澄清「不用 API」**：所有云端模型——包括免费的智谱 GLM-Flash、硅基流动免费模型——**都通过 HTTP API 调用**，区别只在「收费/免费」，不在「用不用 API」。「不用 API」的唯一途径是本地部署模型。i.MX6ULL 板子本身跑不动，但可以**局域网自建 Ollama**（在 PC 上跑，开发板 HTTP 访问），做到「不依赖公网云、不花钱」。故采用**三级降级**：

```text
L1 规则意图（离线本地，永远可用）
L2 局域网 Ollama（PC 跑 qwen 小模型，免费自建）
L3 免费云 API（智谱 GLM-Flash 兜底）
```

| 层 | 方案 | 接口 | 成本 | 备注 |
|---|---|---|---|---|
| L2 局域网 | **Ollama**（PC 上跑 qwen2.5:1.5b/3b） | OpenAI 兼容（`http://<PC_IP>:11434`） | 免费 | 不依赖外网，现场演示连 PC 即可 |
| L3 云端 | **智谱 GLM-Flash** | OpenAI 兼容 + 原生 | **免费（长期）** | ✅ 兜底：支持 function calling、中文好 |
| L3 备选 | 硅基流动 | OpenAI 兼容 | 注册赠额 + 部分免费 | 工具调用好 |
| L3 备选 | Gitee 模力方舟 | OpenAI 兼容 | GLM-4.6V-Flash 0 元 | 还能识图 |
| L3 备选 | OpenRouter / Gemini | OpenAI 兼容 | free 模型/免费层 | 需稳定访问境外 |

### 1.3 多路视频源

| 源 | 优势 | 劣势 | 适用 |
|---|---|---|---|
| 本地 USB UVC（V4L2） | 免驱、直接 | 受 USB 口数限制 | 核心、必做 |
| 网络 RTSP | 可多路、远程 | 需 IP 摄像头/解码压力 | 扩展、P4 |

### 1.4 传感器 GPIO 扩展

| 方案 | 说明 | 结论 |
|---|---|---|
| 直连 GPIO | 引脚够用则最简单 | 优先 |
| MCP23017（I2C） | 扩 16 路，引脚不足时 | 备选 |

### 1.5 远程控制方案（手机网页 → 微信小程序）

| 方案 | 架构 | 优点 | 缺点 | 结论 |
|---|---|---|---|---|
| 手机网页（ESP Web Server） | 浏览器直连 ESP-01S | 简单、无云 | 仅局域网、功能弱 | 弃 |
| **微信小程序 + MQTT 云中转** | 小程序↔云 Broker↔设备 | 标准 IoT、可远程、微信生态 | 需备案域名+WSS | ✅ 采用 |
| 局域网直连小程序 | 小程序连设备 IP | 无云 | 正式版受限 | 弃 |

- 微信小程序正式版只能访问备案域名（HTTPS/WSS），不能直连局域网 IP，故用 MQTT 云中转。
- 设备侧 ESP-01S 跑 `PubSubClient`（已实测可连手机热点），开发板 UART 交互。
- 落地：EMQX Cloud 已建；小程序用 `wx.emqxcloud.cn`（EMQX 小程序专用已备案域名）+ mqtt.js v4.2.1，框架已搭在 `miniprogram/`。

## 2. 已检索开源项目分析与可借鉴点

| 项目 | 平台/链接 | 借鉴点 |
|---|---|---|
| **mmproject-imx6ull**（guomin-w） | GitHub | V4L2 采集 + ALSA 音频 + FFmpeg 在 i.MX6ULL 的落地方案；相机/播放线程模型 |
| **Linux_smart_home**（heiweilu） | GitHub | i.MX6ULL 智能家居：DHT11/SR501/SG90/AP3216C 驱动 + MQTT + Qt；linuxfb+tslib 环境变量写法 |
| **NetvedioPlayer**（Jay-ms） | GitHub | Qt MVC + 4 路 RTSP + FFmpeg 多线程解码 + 云台控制 |
| **feiyangqingyun** 视频监控 | GitHub/Gitee | 1/4/9/16 分屏、轮询、加密保存播放记录、停靠模块 |
| **某开源平台**（本地参考） | 用户提供 | 4 路监控 MVC、采集→H264→mp4 真实帧率、LinkageEngine 联动、AppContext 权限、人脸 Haar+LBPH |
| sherpa-onnx（k2-fsa） | GitHub | 离线 KWS/ASR/TTS；keywords.txt 自定义唤醒词（拼音 + @中文） |

### 2.1 关键工程经验（从参考项目提炼）

1. **真实帧率坑**：h264 裸流无时间戳，转 mp4 必须传 `帧数/实际秒数`，否则时长被压缩。
2. **中文路径坑**：OpenCV 3.x（MinGW 32）窄字符 fopen 遇中文路径打不开文件 → 目录纯英文。
3. **linuxfb + 触摸**：`QT_QPA_GENERIC_PLUGINS=tslib:/dev/input/eventN` + `QT_QPA_PLATFORM=linuxfb:fb=/dev/fb0` + tslib 环境变量，否则点不动。
4. **唤醒词**：sherpa-onnx 按拼音建模，`keywords.txt` 每行「拼音 token 序列 + @ + 中文名」，如「小犇」需查/写对应拼音 token。
5. **多路隔离**：每路采集线程独立 `volatile bool stop`，互不干扰。
6. **布防 vs 规则时段**：两者是两回事，非布防时段不产生移动侦测事件。

## 3. 未采用/需注意的取舍

| 取舍 | 原因 |
|---|---|
| 不用 QtSql | 沿用 某开源平台 原生 sqlite3 C 接口 |
| OpenCV 人脸/移动侦测降级 | 528MHz 跑深度学习不现实，用 Haar + 帧差轻量方案 |
| 云端 ASR/TTS 作兜底 | 离线优先，联网时才用云端提升效果 |
| 不做 MCP 多平台接入 | 项目范围外，仅预留 `ToolRegistry` 可扩展点 |
