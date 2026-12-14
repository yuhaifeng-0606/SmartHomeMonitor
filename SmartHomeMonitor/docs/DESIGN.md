# 整体设计方案（DESIGN）

> 展开 ARCHITECTURE 的详细设计：硬件接线、线程模型、数据流、各模块设计、数据库表、关键接口。
> 原则：简单优先；每处设计注明「为什么」与「取舍」。

---

## 1. 总体设计思路

- **分层 MVC**：界面只管显示，controller 编排，model 管业务规则，data 只管 CRUD（照搬 某开源平台 已验证的骨架）。
- **线程隔离**：采集/编码/传感器采样/音频/AI 各自线程，界面线程只收信号刷新，避免卡 UI。
- **统一抽象**：多路监控统一为 `FrameSource`（本地 UVC / 网络 RTSP 两种实现）；传感器统一为 `SensorDriver` 接口。
- **先跑通单路，再加多路**；先本地采集，再网络源。

## 2. 硬件资源与接线规划（先看约束）

### 2.1 平台

| 项 | 值 |
|---|---|
| 核心板 | 野火 6ULL-S1 Mini（eMMC），ARM Cortex-A7 @ 528MHz |
| 屏 | 4.3 寸 RGB 电容触摸屏（Goodix 触摸，I2C） |
| 摄像头 | USB UVC（V4L2），可 USB Hub 扩多路 |
| 网络 | 板载网口 + ESP-01S（UART） |
| 系统 | Debian / Buildroot Linux，systemd |

### 2.2 引脚规划（以野火原理图为准，此处为建议映射）

| 模块 | 引脚类型 | 建议引脚 | 备注 |
|---|---|---|---|
| DHT11 ×2 | GPIO（单总线） | GPIO1_IO02 / IO03 | 时序敏感，需驱动/忙等 |
| HC-SR501 | GPIO 输入 | GPIO1_IO04 | 中断或轮询 |
| 烟雾 DO | GPIO 输入 | GPIO1_IO05 | 型号待补 |
| 火焰 DO | GPIO 输入 | GPIO1_IO11 | KY-026，检测到火焰输出电平 |
| 雨滴 ×4 | GPIO 输入 | GPIO1_IO06~09 | 可轮询 |
| 声音 DO | GPIO 输入 | GPIO1_IO10 | |
| HC-SR04 Trig/Echo | GPIO 输出+输入 | GPIO1_IO18/IO19 | Echo 测脉宽 |
| 红外接收 | GPIO 输入 | GPIO1_IO20 | 39.5K 解调 |
| 蜂鸣器 | GPIO 输出 | GPIO1_IO21 | 有源，高电平响 |
| 继电器 | GPIO 输出 | GPIO1_IO22 | 经三极管驱动 |
| 风扇 | GPIO 输出 | GPIO1_IO23 | 经 MOS 驱动 |
| TM1637 CLK/DIO | GPIO | GPIO1_IO24/IO25 | 软件 I2C 时序 |
| SG90 | PWM | 硬件 PWM（或软件） | 50Hz 脉宽控制 |
| OLED SSD1306 | I2C1 SDA/SCL | 与触摸分时/分地址 | 地址 0x3C |
| ESP-01S | UART2 TX/RX | /dev/ttymxc1 | 3.3V，勿接 5V |

### 2.3 约束与对策（评审关注点）

1. **RGB LCD 占大量引脚** → 剩余 GPIO 有限，17+ 路 GPIO 需核对原理图；不足用 **MCP23017（I2C）扩 16 路**，雨滴/声音/烟雾等低速信号走扩展。
2. **无 GPU/VPU** → H.264 软件编码，单路 640×480@15fps，多路 480×272@10fps。
3. **单核 528MHz** → 多路 + AI 语音要分优先级：唤醒词 KWS 用轻量模型常驻；重活（编码）线程降优先级。

## 3. 多路视频监控模块（核心卖点 A）

### 3.1 参考与借鉴

| 来源 | 可借鉴点 |
|---|---|
| 某开源平台（本地） | 4 路通道抽象、`SurveillanceThread` 每路一线程、`CEncoderToH264`(YUV→H264)、`CTranceToDest`(h264→mp4 真实帧率)、`MonitorChannelModel`+`MonitorController` 库为权威源 + AppConfig 缓存 |
| NetvedioPlayer（GitHub） | Qt MVC + 4 路 RTSP + FFmpeg 多线程解码 |
| feiyangqingyun（GitHub/Gitee） | 1/4/9 分屏切换、轮询、加密保存播放记录 |
| mmproject-imx6ull（GitHub） | V4L2 + FFmpeg 在 i.MX6ULL 上的落地方案 |

### 3.2 通道模型（关键抽象）

```cpp
// 一路监控通道（存 SQLite t_monitor_channel）
struct MonitorChannelInfo {
    int     channelNo;      // 1~4
    QString sourceType;     // "local"(V4L2) / "rtsp"
    QString cameraName;     // 本地:/dev/video0 ; 网络: rtsp://...
    QString videoDir;       // h264 存储目录 ★不写 eMMC，指向电脑端挂载点 /mnt/nas 或 U 盘 /media/usb0（见 §3.6）
    QString imageDir;       // 抓图目录
    int     intervalMin;    // 分片间隔(分钟)
    int     enable;         // 是否开启
};
```

### 3.3 采集流水线（每路一个线程）

```text
FrameSource(V4L2/RTSP) ──解码──▶ 原始帧 ──┬──▶ RGB(QImage) ──信号──▶ 界面 toImg(channel,img)
                                           └──▶ 录像：MJPG 压缩包直存 MKV（不重编码）
```

- **录像为什么直存 MJPG 而不是重编码 H.264**：i.MX6ULL 是 528MHz 单核，软件 H.264 编码实测只有 ~1.6fps，而且编码跑在采集线程里会把显示一起卡死（实测 5s 只出 8 帧）。摄像头本身就是 MJPG 输出（已压缩），直接 mux 进 MKV 几乎零开销，录像期间显示不卡。
- **容器用 MKV 而不是 MP4/AVI**：板端实测 FFmpeg movenc 对 MJPEG 有缺陷（fourcc 写成 `mp4v`、时长错成 0.09s）；AVI 又按 time_base 反推帧率（1000fps 错乱）。MKV 逐包保留墙钟时间戳，时长/帧率都正确（30 帧/1.43s 全解码成功）。
- **多路互不干扰**：`volatile bool m_stop` 每线程独立。

### 3.4 线程模型

```text
主线程(GUI) ── 只收 toImg 信号刷 QLabel/QPixmap
SurveillanceThread × N（每路一个，采集+编码+写文件）
PlaybackThread × 1（回放时解码 .mp4/.h264）
```

### 3.5 分屏

- 1/4 分屏；4 路用 `QGridLayout 2×2`；每格是一个 `VideoWidget`（接收 toImg 信号画图）。

### 3.6 存储分级（大文件不落开发板）

> 开发板 eMMC 容量有限且写入寿命短（天天录 24h 几个月就磨损），故大文件一律外置。

```text
eMMC（板载，只放不常写的小数据）
   ├─ Linux 系统 + 可执行程序
   ├─ SQLite 数据库（t_user/t_device/t_alarm/t_linkage_rule/t_setting/t_ai_memory 等）
   └─ 配置文件
大文件（视频/抓图/传感器历史归档）→ 电脑端
   ├─ 主：NFS/SMB 挂载电脑共享目录 → /mnt/nas，videoDir/imageDir 指向它
   └─ 备：U 盘 /media/usb0（离线演示/无网络时）
```

- 传感器历史 `t_sensor_data` 增长快，只保留最近 N 天，更早归档到电脑端。
- 这条是项目亮点：**「eMMC 保系统，大文件走网络/外置，兼顾寿命与容量」**。

**★ 共享方向必须写清楚：PC 把目录共享出去，板子挂载，不是反过来。**

> 常见误区：为了"让 PC 能看到板子的录像"，有人在板子上起 Samba/NFS 服务端，
> 让 PC 去 `\\192.168.14.99\record` 挂载。**这个方向是错的**，理由三条：

| 理由 | 说明 |
|---|---|
| eMMC 写寿命 | 录像先落板载 eMMC 再被 PC 拉走，等于每段视频写两次闪存；天天录几个月就磨坏 |
| 板子算力/内存 | i.MX6ULL 528MHz / 2MB 内跑 smbd + 磁盘 IO 调度，与采集线程抢 CPU（实测软件 H.264 掉到 1.6fps 就是这个原因） |
| PC 播放路径 | 录像在板上，PC 端"能列出、能删、不能播"——回放页要先把整个文件拉下来才有画面 |

**正确方向**：

```text
PC（Windows）                            板子（i.MX6ULL）
  D:\Graduation_project\SmartHomeData  ──NFSv3（WinNFSd 导出别名 /nas）──▶  mount → /mnt/nas
                                                            │
                                          采集线程直接 avio_open("/mnt/nas/record/ch1_xxx.mkv")
                                                            │
  D:\Graduation_project\SmartHomeData\record\ch1_xxx.mkv ◀─────────────────────┘   （文件其实一直在 PC 上）
```

好处：① 视频**一次都不落 eMMC**；② PC 回放页打开的就是本地路径，零拷贝、能直接播；
③ 板子只承担"写网络流"，不需要跑任何文件服务。

#### 3.6.1 已经落地了（2026-12-08 实测）

| 组件 | 位置 | 干什么 |
|---|---|---|
| PC 端 NFS 服务端 | `tools/nfs/WinNFSd.exe`（2.4.0，274,944 B）+ `tools/nfs/start-nfs.bat` | 把 `D:\Graduation_project\SmartHomeData` 以别名 `/nas` 导出，免认证、免装驱动 |
| 板端挂载脚本 | `net/nas-mount.sh` → 装到 `/usr/local/sbin/` 与 `<exe>/net/` | 解析 PC 地址 → ping 预检 → `mount -t nfs` 3 次重试 → 建 record/snapshot → 写探针 |
| 板端开机挂载 | `net/systemd/smarthome-nas.service`（oneshot，`Before=smarthomemonitor`） | 开机先挂 NAS 再启动采集，失败不拖累开机 |
| 落点解析 | `core/storagepath.{h,cpp}` | 三级降级 NAS → U 盘 → 本机；`--storage` 一条命令自检 |
| PC 端回放映射 | `StoragePath::localize()`，回放页 `onPlayClicked` 调用 | `/mnt/nas/record/x.mkv` → `D:/Graduation_project/SmartHomeData/record/x.mkv`，直接本地播 |

**为什么是 NFS 而不是 CIFS（这是本题最硬的一个约束）：**

```text
板子 /lib/modules/4.19.35-imx6/kernel/fs/ 下只有：
    binfmt_misc  btrfs  fat  isofs  nfs  nfs4?  nls  overlayfs  udf
→ 没有 cifs.ko；modprobe cifs 报 "Module cifs not found"
→ 装 cifs-utils 也没用（它只提供 mount.cifs 用户态，内核侧仍缺）
→ mount -t cifs 必然 unknown filesystem type
而 nfs 客户端是内核内置的（nfs-common 已装，/sbin/mount.nfs 在），所以只能走 NFSv3。
```

**实测数据（板子 192.168.14.99 ↔ PC 192.168.14.51，100M 网口）：**

| 项目 | 结果 |
|---|---|
| 挂载 | `192.168.14.51:/nas on /mnt/nas type nfs (rw,vers=3,rsize=32768,wsize=32768,soft,nolock,proto=tcp)` |
| 双向读写 | 板子写 2MB → PC 侧 md5 `52850f07…` 完全一致；PC 写文件 → 板子 `cat` 可读 |
| 写速度 | 4MB 用时 463~527 ms ≈ **8~10 MB/s**（受 100M 网口与 NFSv3 单连接限制） |
| 容量 | `df -h /mnt/nas` → **652G，可用 192G**（PC 的 D 盘） |
| **真实录像落盘** | `--recordtest` 录 6 秒：147 帧 / **11,691,519 字节**，路径 `/mnt/nas/record/ch1_20261208_164932.mkv`；PC 侧 `D:\Graduation_project\SmartHomeData\record\` 同名文件**字节数完全一致**、文件头 `1A 45 DF A3`（合法 Matroska EBML），双击即播 |
| 掉线自动补挂 | 手动 `umount` 后新建一条客户端连接，日志 `NAS 未挂载，尝试挂 PC(192.168.14.51) …` → 12 秒内 `NAS 挂载成功：/mnt/nas/record` |
| 挂载参数取舍 | `soft,timeo=100,retrans=2`：服务端掉线约 3 秒返回 EIO，而不是像 `hard` 那样把调用线程永久卡在内核里（GUI 会直接冻住）；`nolock` 是因为 WinNFSd 不带 NLM 锁服务 |

**三级落点（`core/storagepath.cpp` 的实现规则，讲解按这个口径）：**

| 级别 | 判定方式 | 落点 | 说明 |
|---|---|---|---|
| 1 NAS | `/proc/mounts` 里 `nasRoot` 且 fstype 为 nfs/cifs | `/mnt/nas/record` | 首选，一次都不落 eMMC |
| 2 U 盘 | 常见挂载点 `/media/usb0`、`/media/sda1`… 且 fstype 为 vfat/ext4 | `<usb>/record` | 演示没网/没带笔记本 |
| 3 本机 | 以上都没有 | `<exe>/record` | 兜底，日志会警告"写的是 eMMC" |

> **判定为什么只读 `/proc/mounts`、不去 stat/写目标目录**：NFS 掉线时
> `access()`/`open()` 会阻塞在内核里，GUI 线程一调就整个界面冻住。
> 真正的 IO 超时控制交给 mount 选项（soft/timeo），代价是"挂载项还在但已失效"
> 需要靠 60 秒一次的看门狗重挂（`main.cpp` 里的 `nasWatch`）。

**PC 地址从哪儿来（换 DHCP 也不用改配置）：**

```text
1) 主程序 SyncServer 收到客户端接入 → tryMountPcShare()
   → 写 /run/smarthome/pc.ip（把 ::ffff:x.x.x.x 还原成点分十进制）
   → 若此时 NAS 没挂上，顺手异步调一次 nas-mount.sh
2) nas-mount.sh 优先读 /run/smarthome/pc.ip，其次 ini 的 [storage] pcHost
3) 主程序每 60 秒看一次：没挂上就重挂（PC 关机时脚本 ping 预检会秒退，不拖累）
```

**三个踩过的坑（写进文档免得重犯）：**

| 现象 | 根因 | 处理 |
|---|---|---|
| WinNFSd 跑起来 CPU 96% 单核、日志 1 分钟涨 680MB | 它是带交互命令行的控制台程序，stdin 一旦 EOF 就在空转读未初始化缓冲区 | 喂一个永不结束的空输出流：`powershell -Command "while($true){Start-Sleep -Seconds 60}" \| WinNFSd.exe …`，CPU 回到 0% |
| `mount` 报 `access denied by server` | 启动命令里的别名 `/nas` 被 Git Bash 当 Unix 路径转成了 `D:/…/PortableGit/nas`（日志里 `path alias is:` 可直接看到） | 启动前 `MSYS_NO_PATHCONV=1`（或改用 cmd 的 bat） |
| 板子日志显示 `尝试挂 PC(::ffff:192.168.14.51)` 然后一直失败 | Qt 的 `peerAddress().toString()` 对 IPv4 客户端返回 IPv4-mapped 形式，ping/mount 不认 | `tryMountPcShare` 里剥掉 `::ffff:` 前缀，脚本里再兜一次 |
| 脚本在板上报 `/bin/sh^M: bad interpreter` | 用 Windows 侧 Python 文本模式改写脚本，`\n` 被写成 `\r\n` | 上传前统一转 LF（`d.replace(b'\r\n', b'\n')`），或板上 `dos2unix` |
| 板子能 ping 通 PC 但 `mount` 一直超时 | Windows 防火墙拦了 portmap/mountd/nfsd | 放行 **111 / 1058 / 2049**（TCP+UDP）；本机当前 Public 配置文件是关闭状态所以直连通 |

**日常怎么用（三条命令）：**

```bash
# PC：开共享（可做进开机启动）
D:\项目项目\SmartHomeMonitor\tools\nfs\start-nfs.bat

# 板子：看这段录像到底会写哪儿（kind=nas 才是对的）
cd /root/SmartHomeMonitor/bin && QT_QPA_PLATFORM=offscreen ./SmartHomeMonitor --storage

# 板子：实拍 6 秒，验证"录像真的落到 PC 上"（--recordtest）
cd /root/SmartHomeMonitor/bin && QT_QPA_PLATFORM=offscreen ./SmartHomeMonitor --recordtest
#   录完去 PC 的 D:\Graduation_project\SmartHomeData\record 里找同名 .mkv，双击就能播

# 板子：手动重挂 / 诊断 / 卸载
/usr/local/sbin/nas-mount.sh --test
/usr/local/sbin/nas-mount.sh --umount
systemctl restart smarthome-nas
```

板子上的 `/mnt/nas` 由 `net/systemd/smarthome-nas.service` 负责，断网时自动回退 `/media/usb0`，
再不行回退 `<exe>/record`（写 eMMC，日志会标 `degraded`）。

## 4. 传感器接入模块（核心卖点 B）

### 4.1 统一接口（简单优先）

```cpp
// 所有传感器实现这个接口，controller 统一轮询/订阅
class SensorDriver {
public:
    virtual bool init() = 0;              // 打开设备/初始化
    virtual QVariant read() = 0;          // 读一次值
    virtual QString name() const = 0;
    virtual int type() const = 0;         // SensorType 枚举
};
```

### 4.2 各传感器实现要点

| 传感器 | 实现要点 |
|---|---|
| DHT11 | 单总线 40bit 时序（微秒级），Linux 下用 `/sys/class/gpio` + `nanosleep` 忙等，或移植野火 dht11 驱动 |
| HC-SR501 | GPIO 输入，上升沿触发事件（可选 GPIO 中断） |
| 烟雾/火焰/雨滴/声音 | 统一走 `SensorDriver` DO 读取电平，AO 可选接 ADS1115（I2C）测模拟强度；火焰用 KY-026 |
| HC-SR04 | Trig 拉高 10us → Echo 高电平脉宽（`clock_gettime` 测）→ 距离=脉宽×0.017cm |
| 红外接收 | 解码 NEC 协议（9ms 引导 + 32bit），GPIO 中断 + 定时器 |
| TM1637 | 软件 I2C（CLK/DIO），写显示寄存器显示数字 |
| SSD1306 OLED | I2C 写命令/数据，I2C 地址 0x3C |
| SG90 | PWM 50Hz，0.5~2.5ms 脉宽对应 0~180° |
| 继电器/风扇/蜂鸣器 | GPIO 输出，低/高电平驱动 |

### 4.3 采样调度

- 一个 `SensorController` + `QTimer`（1s）轮询所有低速传感器（温湿度/烟雾/火焰/雨滴/声音/距离）。
- 高速/中断型（SR501、红外接收）用 GPIO 中断 + 事件回调，不占轮询周期。

## 5. 报警联动模块（核心卖点 B）

### 5.1 模型（照搬 某开源平台 LinkageEngine）

```text
事件进来 → 查规则(t_linkage_rule) → 做动作
事件类型: motion(移动) / smoke(烟雾) / fire(火焰) / pir(人体) / rain(雨滴) /
          sound(声音) / distance(距离越界) / device_off(离线)
动作: 1抓图 2录像 3弹窗 4蜂鸣器 5记日志 6继电器 7舵机
```

- **布防**（`t_setting.arm`）与**规则时段**是两回事：非布防时段不产生移动侦测事件；规则时段管这条规则何时生效，两者都满足才动作。
- 抓图/录像做成**可注入回调**（`setSnapshotHandler`），交付前不注入只记日志，流程不崩。

### 5.2 事件流

```text
传感器/SR501/移动侦测 ──▶ SensorController/视频线程 ──▶ LinkageEngine::raiseEvent(ctx)
   ──▶ 写 t_alarm(status=0) ──▶ 匹配规则 ──▶ 执行动作 ──▶ 信号通知界面
```

### 5.3 联动录像：它是**可选动作**，而且要录"触发前"（★ 最容易被误解的一处）

#### (1) 报警不必然录像

动作码 2（录像）与 1抓图/3弹窗/4蜂鸣器/5记日志/6继电器/7舵机是**并列的可选项**，
由 `t_linkage_rule` 逐条配置，**不是每条阈值报警都必须录**。

阈值越限（smoke / fire / rain）默认只做「5 记日志 + 4 蜂鸣器」，理由：

| 理由 | 说明 |
|---|---|
| 存储成本 | 单核 528MHz + eMMC 寿命有限；每条报警都录 5s，一天几十条就是几百 MB |
| 信息量 | 烟雾/火焰/雨滴越限是"点"事件，画面里根本看不出来，录了也是废片 |
| 真正需要画面的 | 人体移动（pir / motion）—— 要回答的是"**谁**进来了" |

默认规则（`guide/schema.sql` 的 `t_linkage_rule` 种子）：

| 事件 | 动作 | 备注 |
|---|---|---|
| smoke / fire / rain | 5 记日志 + 4 蜂鸣器 | 不录，省空间 |
| pir / motion | 5 记日志 + 1 抓图（+ 可选 2 录像） | 录像默认关，按需在设置页打开 |

#### (2) 要录就录"触发前几秒 + 触发后 5~10 秒"

只录报警**之后**的画面有个致命问题：**最关键的 1~2 秒在触发之前**。
人从画面外走进来 → SR501 触发 → 这时才开始录，画面里人已经走到中间了，
回放时看不出"从哪来、手里拿的什么"。标准做法是双窗口：

| 窗口 | 时长 | 说明 |
|---|---|---|
| Pre-roll（触发前缓冲） | 3~5 s | 采集线程一直在转的环形缓冲，触发瞬间把已有帧"倒出来" |
| Post-roll（触发后录制） | 5~10 s | 触发后继续录，覆盖走开 / 动作结束 |

**在 i.MX6ULL 上怎么落地（不能真开两条流）：**

- 采集线程本来就握着一份 MJPG 原始 packet 流（`SurveillanceThread` 拿到帧、编码之前）。
- 加一个**几乎不吃 CPU 的环形队列**：`QQueue<MjpgPacket>`，按 `预录秒数 × 帧率` 限长
  （MJPEG 4 Mbps ≈ 500 KB/s，5 s ≈ 2.5 MB，板子内存扛得住；超长就丢最旧的包）。
- 触发时：把队列里已有的包**先写进文件**，再继续录 post-roll 秒数，然后收尾。
- **仍然直存 MJPG 进 MKV，不做重编码**（见 §3.7）：
  528MHz 单核软编 H.264 实测只有 ~1.6fps，缓冲录像再叠一层编码必然把显示卡死。

#### (3) 边界与约束（评审可能追问的点）

| 问题 | 处理 |
|---|---|
| 片段多长 | **固定 5 s**（pre 3s + post 5s ≈ 8s 也可），再短看不出过程，再长 eMMC 吃不住 |
| 掉电 | 录中只调 `av_write_trailer` 收尾；**先写 `.part` 临时名，收尾成功才 rename**，回放页只列 `.mkv`，永远不会列出坏文件 |
| 文件名 | 必须带通道 + 时间戳 + 事件：`ch2_20261208_142530_alarm_smoke.mkv` |
| 与报警表关联 | `t_record` 增 `alarmId` 外键，报警页点一条 → 直接跳到对应片段 |
| 写盘失败 | 写 `/mnt/nas` 失败（网络断/PC 关机）→ 回退 `/media/usb0` 并在 detail 标 `fallback`；**不能因为存不了就把报警也丢了** |
| 登记时机 | **文件写完再登记 `t_record`**，避免数据库里有行、磁盘上没文件 |

**一句话总结（可直接写进项目文档/汇报）**：
> 联动录像是规则动作码 2，默认不开启；开启后录的是「触发前 3~5 秒 + 触发后 5~10 秒」的
> 缓冲片段，直存 MJPG 不重编码，先落 PC 共享目录再登记数据库，掉电只亏 `.part` 不影响报警记录。

## 6. AI 语音管家模块（核心卖点 C，参考 AI 笔记）

### 6.1 智能体模型（笔记原文）

```text
智能体 = 感知 + 决策 + 执行 + 记忆
  感知 = 麦克风（音频采集）
  决策 = LLM（智谱 GLM-Flash，免费）
  执行 = function calling 工具（控设备/查状态/布防）
  记忆 = 上下文（短期，上限可配）+ SQLite（长期）
```

### 6.2 语音链路状态机

```text
idle ──KWS命中──▶ listening ──ASR成句──▶ thinking(LLM+ReAct) ──▶ speaking(TTS) ──▶ idle
   ▲                                                                        │
   └────────────────── 失败/超时（30s）回 idle ──────────────────────────────┘
```

| 阶段 | 方案 | 离线/在线 |
|---|---|---|
| 唤醒词 KWS | sherpa-onnx 流式 Zipformer（keywords.txt 自定义「小余」拼音） | 离线，常驻轻量 |
| ASR | sherpa-onnx 流式 ASR（中文 zipformer/paraformer） | 离线为主 |
| LLM | 三级降级（见 §6.7）：规则意图 → 局域网 Ollama → 智谱 GLM-Flash | 离线→局域网→在线 |
| 工具 | function calling + ReAct（≤20 次） | 本地工具 |
| 记忆 | `save_user_info`/`load_user_info` 存 t_ai_memory | 本地 |
| TTS | sherpa-onnx VITS 离线 TTS（或云端） | 离线 |

### 6.3 工具清单（function calling）

| 工具名 | 作用 | 调用的模块 |
|---|---|---|
| get_sensor | 查温湿度/烟雾/距离/雨滴/人体 | SensorController |
| get_monitor_status | 查哪几路在录 | MonitorController |
| set_device | 开关继电器/风扇/蜂鸣器/舵机 | SensorController |
| arm / disarm | 布防/撤防 | LinkageEngine |
| query_alarm | 查最近报警 | AlarmModel |
| start_record / stop_record | 某路录像开关 | MonitorController |
| save_user_info / load_user_info | 长期记忆 | AiMemory |

### 6.4 ReAct 循环（笔记原文原则）

```text
决策 → 执行 → 观察：做一步看结果，好则下一步，不好则重做该步；
最多 20 次，超限反馈并停止；每次调工具前打印工具名。
```

### 6.5 音频设备

- 麦克风：USB 声卡 + **USB 麦克风**（或带麦克风的 USB 摄像头）；采样 16kHz 单声道 16bit。
- 扬声器：USB 声卡的 3.5mm 输出接**有源小音箱/喇叭**（USB 声卡只是声卡，不含麦克风与喇叭，需另配）。
- 唤醒词默认「小余」，可改（`keywords.txt` 拼音 token + @中文显示名）。

### 6.6 网络角色（WIFI 能聊天的前提）

- **WIFI（ESP-01S / 板载网口）只是网络通道**，不是 AI 能力来源。
- 结论：连上 WIFI **可以**像智能 AI 聊天，但「大脑」按 §6.7 三级降级选择。

### 6.7 大模型三级降级（解决「断网/大模型不可用」）

```text
L1 规则意图（默认，离线，永远可用）
      ↓ 失败（意图模糊/解析不了）
L2 局域网 Ollama（免费，自建，答常见问题）
      ↓ 不可用（PC 没开 / 没连局域网）
L3 免费云 API（智谱 GLM-Flash 兜底）
```

| 层 | 方案 | 依赖 | 说明 |
|---|---|---|---|
| L1 规则意图 | 本地关键词/正则 + 固定动作映射 | 无 | 覆盖高频指令：查温湿度、开关灯/风扇、布防撤防、查报警。断网也能用 |
| L2 局域网 Ollama | 用户 Windows 电脑跑 Ollama + qwen2.5 小模型，开发板经局域网 HTTP 访问 `http://<PC_IP>:11434` | 局域网 + PC 开机 | 完全免费、不依赖外网；现场演示连 PC 即可 |
| L3 免费云 API | 智谱 GLM-Flash（OpenAI 兼容） | 外网 | 兜底；上下文 30 条，流式 |

- 判定顺序：先走 L1 规则匹配，命中直接执行（快、离线）；未命中才升 L2/L3 大模型。
- 这样「断网也能答常见指令、有 PC 就走局域网、都没有才上云」，正好对应 README 约束第 4 条「大模型不可用」的解法。

### 6.8 落地实测 + 架构决策（2026-12-09 追平，供 P3 开工参照）

#### 6.8.1 板端算力实测（不乐观，但结论有数据支撑）

| 项 | 实测值 |
|---|---|
| 设备 | i.MX6ULL 单核 Cortex-A7 528MHz / 512MB（可用 351MB） |
| 推理包 | sherpa-onnx **v1.9.27** linux-arm-gnueabihf（官方 v2.0.3 不兼容，见下） |
| KWS 模型 | wenetspeech 3.3M zipformer **int8** |
| 模型加载 | **~52 秒**（每次进程启动） |
| 解码 5.2s 音频 | ~10 秒 → **RTF ≈ 1.9**（比实时慢近 2 倍） |

**结论：板端离线跑 ASR/KWS 无法实时**（常驻唤醒会持续累积延迟）。3.3M 已是最小档。
对照：树莓派 4B（四核 A72 1.5GHz）同模型 RTF 0.3~0.5；树莓派 Zero 唤醒还行、识别吃力。
i.MX6ULL 比 Pi Zero 更弱，离线识别不可行是硬结论，不是偷懒。

#### 6.8.2 官方包为什么板端加载不了（两个独立坑）

| 版本 | 问题 |
|---|---|
| v2.0.3 armhf | ① 段对齐 0x10000 + separate-code 第三段（vaddr<offset）→ 内核 4.19 报 `address/offset not properly aligned`；② 要求 GLIBC_2.34（板上 2.28） |
| v1.9.27 armhf | 段对齐正常（只有 2 个 LOAD 段），但要求 libm 的 `exp/log/log2/pow@GLIBC_2.29` |

**兼容层三件套（已验证可用，留在 `third_party/sherpa/`）**：
1. `libm-2.29.so`（Ubuntu 19.04 提取）替换包内 libm.so.6
2. `libstdc++.so.6.0.26`（GCC 9.1）替换包内 libstdc++.so.6
3. 板载 glibc 2.28（libc 未动）

#### 6.8.3 主流实践（i.MX6ULL 语音项目的公开做法）

调研多个开源项目（VoiceControl-SmartDevice / iMX Smart Voice / 掘金实测等），一致结论：
**i.MX6ULL 语音终端 = 「边缘采集 + 本地规则快速控制 + PC/云重推理」三层协同**，
没有人在 528MHz 上硬扛 ASR。典型链路：板端录音(ALSA) → Socket/HTTP 发服务器 →
服务器 ASR + LLM → 回传 TTS 音频 → 板端播放。本设计复用这个已被验证的架构。

#### 6.8.4 本设计最终架构（P3 开工依据）

```text
[板端 i.MX6ULL]                          [PC 端（本机 x86）]
  摄像头麦(card:按名 Web Camera) ──PCM 16k──┐
  │ 录音/放音线程（ALSA）                    │  AUDIO 帧（9500 协议扩展）
  │ 放音→USB声卡(card:按名 USB PnP Sound Device)
  │ 触摸屏"按住说话"触发（主） / 板端轻量 KWS（可选加分）
  ▼
  SyncServer(9500) ────────────────▶  RemoteClient → sherpa-onnx KWS/ASR
                                                  │
                                  智谱 GLM-Flash(LLM+ReAct 工具) ← L1 规则兜底
                                                  ▼
                                   sherpa-onnx VITS(TTS) → AUDIO 帧回传 → 板端放音
```

关键点：
- **设备按 `/proc/asound/cards` 名字匹配**（`USB PnP Sound Device`=播放、`Web Camera`=录音），
  **绝不写死 card 号**（文档 12-06 记声卡 card 1，12-09 实测变 card 0）。
- **声卡 HID 端点必须解绑**（`echo 1-1.x:1.3 > /sys/bus/usb/drivers/usbhid/unbind`），否则录音 xrun。
- 触发方式：**触摸屏"按住说话"为主**（最稳）；板端常驻 KWS 作为加分项，视剩余时间定做不做。
- LLM 仍按 §6.7 三级降级（L1 规则 → L2 局域网 Ollama → L3 智谱），ASR 放 PC 端不破坏这条。
- 9500 协议新增 `AUDIO` 帧：上行 `{ev:"audio", data:<base64 PCM>}`、下行 `{ev:"tts", data:<base64>}`，复用现有 SyncServer/RemoteClient。



```text
t_user            (id, account, password_md5, name, role_id, status, create_time)
t_role            (id, code, name)
t_role_priv       (role_id, priv_code)          -- 权限
t_device          (id, name, type, pin, channel, unit, enable)  -- 传感器/设备注册
t_sensor_data     (id, device_id, value, unit, create_time)      -- 采样历史
t_alarm           (id, type, device_id, channel_id, detail, status, handle_by, handle_time, create_time)
t_monitor_channel (channel_no, source_type, camera_name, video_dir, image_dir, interval_min, enable)
t_record          (id, channel_no, path, start_time, end_time, size)
t_linkage_rule    (id, name, event_code, event_type, action, param, channel_id, time_begin, time_end, enable, priority)
t_setting         (key, value)                  -- arm 布防、阈值、网络、音频、AI 参数
t_face            (account, label)              -- 人脸登录：账号 <-> LBPH 标签
t_ai_memory       (id, k, v, update_time)       -- AI 长期记忆
t_ai_conversation (id, role, content, create_time)  -- 对话记录（可选）
t_log             (id, level, module, content, create_time)
```

> 主程序**不建表**，表结构由 `guide/schema.sql` 执行得到（照搬 某开源平台 约定）。

## 8. 数据流总图

```text
[摄像头/V4L2、RTSP]──▶video/采集线程──▶MJPG直存MKV──▶录像回放
        │(帧信号)                                        │ 大文件
        ▼                                               ▼
[界面 多路预览]      [传感器 GPIO/I2C/PWM]──▶sensor/──▶SensorController──▶界面展示
                        (DHT11/烟雾/火焰/SR501/雨滴/声音/超声波/...)  │阈值判定
                                                                     ▼
                                                       LinkageEngine──▶t_alarm + 动作(蜂鸣/继电器/抓图/录像/弹窗)
[麦克风]──▶ai/唤醒KWS──▶ASR──▶LLM(三级降级)──▶工具──▶ 同上控制器/查询
                                             └──TTS──▶扬声器
[微信小程序]──MQTT over WSS──▶ 云 Broker ◀──MQTT── ESP-01S ──UART──▶ 开发板(查询数据/控制设备)
[电脑端 /mnt/nas 或 U盘] ◀── 视频/抓图/历史归档（大文件外置，eMMC 只存 SQLite+系统）
[SQLite(eMMC)] ◀── data/SqliteDb ◀── model ◀── controller（小数据持久化走这里）
```

## 9. 关键接口约定（MVC 分层）

| 层 | 关键类 | 对外接口示例 |
|---|---|---|
| controller | MonitorController | `saveChannel()/setEnabled()/unbindChannel()/configFor()` |
| controller | SensorController | `read(type)/setThreshold()/controlDevice(type,on)` |
| controller | LinkageEngine | `raiseEvent(ctx)/handleEvent()/isArmed()` |
| controller | AiAgentController | `startWake()/handleUtterance(text)/tools[]` |
| model | MonitorChannelModel | `channels()/channel(no)/save()/setEnable()` |
| model | AlarmModel | `add()/query(filter)/handle(id)` |
| data | SqliteDb | `exec(sql)/query(sql)/transaction()` |

## 10. 分阶段实现路径（配合 PROGRESS.md）

```text
P0 骨架+环境：交叉编译 Qt/FFmpeg/SQLite；空壳界面 7 页能跑
P1 核心闭环：单路采集→编码→存储→回放 + 数据库 + 监控/回放/报警页
P2 传感器+联动：GPIO 驱动 + 全传感器（含火焰）接入 + 阈值报警 + 联动规则
P3 AI 语音：唤醒→ASR→LLM→工具→TTS 全链路
P4 多路+远程+工程化：多路（本地 UVC；**RTSP 网络源暂缓，代码分支保留**）、微信小程序远程(ESP-01S MQTT)、systemd、自检、测试
```

## 11. 微信小程序远程控制（ESP-01S，核心卖点 D）

> 手机微信小程序远程查看数据、控制设备、下发配置升级。ESP-01S 已实测可连手机热点。

### 11.1 架构（MQTT 云中转）

```text
微信小程序 ──MQTT over WSS──▶ 云 MQTT Broker（EMQX Cloud 免费版 / 腾讯云 IoT）
                                  ▲
                                  │ MQTT（WiFi STA）
ESP-01S（MQTT 客户端 PubSubClient）──WiFi(STA，连路由器/手机热点)
      ▲ UART JSON 双向（115200）
开发板 i.MX6ULL（Qt + net/MqttBridge）
```

- **为什么走云中转**：微信小程序正式版只能访问备案域名（HTTPS/WSS），不能直连局域网 IP，故用云 MQTT 中转（标准 IoT 架构，方案清晰）。
- ESP-01S 烧 Arduino 固件：`ESP8266WiFi` + `PubSubClient` + `SoftwareSerial`（`RX=GPIO3/TX=GPIO1` 与开发板 UART 交叉相连）。
- ESP-01S 走 **STA 模式**（已实测能连手机热点），填 SSID/密码即联网。

### 11.2 Topic 与消息协议（JSON）

```text
smh/{devId}/report   设备→小程序：传感器数据/状态（定时上报 + 变更即报）
smh/{devId}/cmd      小程序→设备：控制指令
smh/{devId}/cfg      小程序→设备：配置升级（阈值/布防时段/AI 参数下发）
smh/{devId}/ota      升级指令（固件 OTA，P4 进阶预留）
```

```jsonc
// 上行 report
{"t":25.3,"h":60,"smoke":0,"fire":0,"rain":0,"dist":120,"arm":1,"alarm":0}
// 下行 cmd
{"dev":"relay","val":1}   {"dev":"fan","val":0}   {"dev":"arm","val":1}
// 下行 cfg（配置升级，即时生效）
{"threshold":{"temp":40,"smoke":1},"arm":{"begin":"00:00","end":"23:59"}}
```

- 开发板侧新增 `net/MqttBridge`：QSerialPort 收发 ESP-01S 转发的 JSON，映射到 `SensorController`/`MonitorController`/`LinkageEngine`。
- 设备 ID（devId）烧录时写入，小程序扫码/输入绑定。

### 11.3 小程序功能（手机端）

| 功能 | 说明 |
|---|---|
| 数据查看 | 温湿度/烟雾/火焰/雨滴/距离/布防/最近报警，MQTT 订阅实时刷新 |
| 设备控制 | 开关继电器/风扇/蜂鸣器、布防/撤防、录像开关、舵机 |
| 配置升级 | 下发阈值/布防时段/AI 参数，即时生效（cfg topic） |
| 报警推送 | 订阅 report 的 alarm 字段，小程序弹窗提醒 |
| 固件 OTA | P4 进阶：上传固件到云，ota topic 通知设备下载刷写（预留） |

### 11.4 可控范围（「合理可控」界定）

- **可远程控**：继电器（灯）、风扇、蜂鸣器、布防/撤防、录像开关、舵机（模拟门锁）。
- **只读**：温湿度/烟雾/火焰/雨滴/声音/距离等传感器值（采集型，不控制）。
- 控制命令统一走 `LinkageEngine` 权限 + 布防校验，避免误操作。

### 11.5 小程序落地（已搭框架）

- 代码位置：`miniprogram/`（原生微信小程序 + mqtt.js v4.2.1，EMQX Cloud 已建）。
- 接入要点（EMQX 官方验证）：
  - 域名 `wx.emqxcloud.cn`（EMQX Cloud 小程序专用，已备案，免自行备案）。
  - 小程序只能 wss，写作 `wxs://wx.emqxcloud.cn:8084/mqtt`（路径 `/mqtt` 必带）。
  - mqtt.js 原生小程序可用版本 v4.2.1；认证用户名密码在 EMQX「访问控制 -> 认证」创建。
- ⚠️ **本项目实际取值**：未绑定 `wx.emqxcloud.cn`，直接用部署专属域名 `a17e8e11.ala.cn-shenzhen.emqxsl.cn`（WSS 8084 / MQTT 8883，账号 `app`/`device`，密码 0606），与 `miniprogram/config/mqtt.js`、`firmware` 固件常量、`微信小程序远程控制-端到端实现流程.md` 完全一致。上表 `wx.emqxcloud.cn` 仅为官方通用示例，照抄会连错。
- 页面：控制台（数据卡片 + 安防 + 设备控制）+ 设置（连接参数）；暗色蓝色玻璃拟态风格。

## 12. 阶段实现路径补充

P4 远程拆三步：① 先打通 ESP-01S 上报 + 小程序只读订阅；② 加控制指令 + 配置下发 + 权限校验；③ 固件 OTA（可选）。

## 13. 人脸识别登录模块（登录增强，参考 meetRec）

### 13.1 目标与范围

在**现有账号密码登录**基础上，新增人脸采集 + 人脸验证登录，不破坏原有登录流程。

- **人脸采集**：录入系统已有账号（admin/operator）的人脸样本，训练 LBPH 模型。
- **人脸登录**：摄像头实时检测人脸 → 识别 → 连续 3 次同一人 → 按账号落到 `t_user` 完成登录。
- **异常反馈**：区分「暂无人脸数据」与「未识别到已注册用户」两类失败，状态栏文字提示。

### 13.2 技术方案（沿用 meetRec / playDemo 已验证实现）

| 环节 | 技术 | 说明 |
|---|---|---|
| 人脸检测 | OpenCV Haar `CascadeClassifier` | `haarcascade_frontalface_alt2.xml`，`detectMultiScale(1.2, 5, min 40×40)` |
| 特征提取 | LBPH（局部二值模式直方图） | `cv::face::LBPHFaceRecognizer::create(1,8,8,8,60.0)`，阈值 60（距离越小越像） |
| 样本 | 灰度 200×200 PGM，直方图均衡抗光照 | 每人 20 张，落盘 `face/dataset/<label>/000.pgm` |
| 模型 | `face/lbph_model.yml` | 识别只看 yml，训练只看 pgm |
| 名单 | `t_face(account, label)` | 账号 <-> LBPH 标签；识别出 label → 查 account → `UserModel::findByAccount` |

### 13.3 类设计与分层

```text
core/FaceLogin       单例，OpenCV 全封在 .cpp（SMARTHOME_HAS_OPENCV 宏守卫）
view/FaceLoginPanel  人脸登录面板（LoginWin 子控件）
view/FaceEnrollPanel 人脸采集面板（LoginWin 子控件）
model/UserModel      新增 findByAccount(account) 供人脸登录查用户
```

- **宏守卫 `SMARTHOME_HAS_OPENCV`**：只有板端（unix）定义并链接 OpenCV 3.2；Windows 调试机不配 OpenCV 也能照常编译，人脸界面提示「未启用」。
- **为什么面板做成 LoginWin 子控件而不是独立 QDialog**：linuxfb 上再开顶层窗口（Qt::Dialog/Qt::Tool）会段错误（历史坑2）；所有反馈走状态栏文字，不用 QMessageBox（也是顶层窗口）。
- **摄像头**：板端 `cv::CAP_V4L2` + `CAP_PROP_FOURCC=MJPG` + 320×240（YUYV 未压缩会 USB 带宽不够）。

### 13.4 登录流程

```text
登录页 → [人脸登录] → 打开摄像头 → Haar 检测 → cropFace(200×200灰度) → LBPH predict
  ├─ 连续 3 次同一 label → t_face 查 account → t_user 查有效用户 → loginSuccess
  └─ 无人脸数据 / 未识别 → 状态栏区分提示，可返回密码登录
```

---

## 14. 账号体系与跨端同步（2026-12-09/10 收尾新增）

### 14.1 为什么需要跨端同步

板端与 PC 端各跑一份程序，**各有一个 `applicationDirPath()/smarthome.db`**：

```
板端  /root/SmartHomeMonitor/bin/smarthome.db
PC    D:/Graduation_project\SmartHomeMonitor\bin\smarthome.db
```

注册只写本端库 → 出现「板端能登、PC 登不了」。因此注册成功后必须把新账号推给另一端。

### 14.2 注册规则（对齐二阶段 meetRec 的 registerUser）

| 校验 | 规则 |
|---|---|
| 账号 | 2~20 字符，不能含空白 |
| 密码 | 至少 3 位 |
| 确认密码 | 必须一致 |
| 重名 | `findByAccount` 先查，存在则拒绝 |
| 角色 | 固定 **操作员（role_id=2）**；管理员不开放自助注册 |
| 存储 | `password_md5 = Md5Util::md5(明文)`，与登录校验同一算法 |

### 14.3 USER 同步协议

| 方向 | 消息 | 处理 |
|---|---|---|
| PC 注册 → 板端 | `USER?account=<url>&md5=<md5>&name=<url>`（行协议） | 板端 `UserModel::addMd5` 幂等写库，回 `{"ok":1}`，再 `broadcastUser` 广播 |
| 板端注册 → PC | `{"ev":"user","account":...,"md5":...,"name":...}`（JSON 广播） | PC 端 `RemoteClient::handleMessage` 收 `ev=user` → `addMd5` 写本地库 |

**关键取舍**：

- **口令传 md5 不传明文**——两端存储本来就是 md5，传明文没有意义且增加泄露面。
- **`addMd5` 幂等**——已存在返回 0（不报错）。两端互推时不会来回报"账号已存在"。
- **命名冲突**：账号唯一约束在各自库内生效；两端同一账号同步后内容一致（名字以先创建者为准，后到者跳过）。

### 14.4 UI 约束（linuxfb）

注册面板、提示弹窗都是 **LoginWin 的子控件**（`setGeometry(rect())` 覆盖显示），
**不能用 QDialog/QMessageBox**——板端 linuxfb 下创建顶层窗口会段错误（见 §2 坑 2）。

面板切换统一走 `showPanel(QWidget*)`：先把**所有**面板 hide 再 show 目标。
`showPasswordPanel()` 必须同时 hide `m_faceLogin / m_faceEnroll / m_registerPanel`，
否则会出现「点返回登录没反应」+「注册成功但界面不变 → 用户重复注册 → 报账号已存在」的连锁。

---

## 15. P4 收尾关键实现（2026-12-09/10）

### 15.1 TTS 播放链路与读行上限（重大修复）

```
板端按住说话 → arecord 采集 → audio 事件推 PC
  → speechd ASR → LLM → reply 文本 → vits 合成 PCM
  → SpeechEngine 收 {ev:tts, data:base64, rate}
  → DataSource::playTts（remote）→ RemoteClient::sendTts
  → 板端 SyncServer::cmdTts → AudioLink::playPcm（aplay 播放）
```

**坑（无声根因）**：`SyncServer::onReadyRead` 的读行缓冲上限原为 **8192 字节**，
而一条 TTS 命令 `TTS?rate=16000&data=<base64>` 实测 **118181 字节**（2.8 秒语音的 base64）
→ 缓冲区每涨到 8K 就被 `clear()`，**完整行永远凑不齐**，板端一次都没收到过 TTS。

**修复**：上限放宽到 **512KB**（约 12 秒语音），保留防滥用能力。
实测回包 `{"ev":"tts","ok":1}`，板端出声。

**状态机兜底**：`speaking` 后若 `idle` 随大包一起被丢，界面会永远停在"播报中"。
`VoiceView` 加 **30 秒超时**（`setState(Speaking)` 时启动 `m_thinkTimer`），超时回待机。

### 15.2 播报开关与音量

- 配置键：`voice.tts.enable`（默认 1）、`voice.tts.volume`（0~100，默认 100）
- 音量实现：**软件缩放** `AudioLink::playPcm` 里按百分比缩放 s16 样本
  （USB PnP 声卡 mixer 只有开关没音量级，且 card 号会变，改数据最稳）
- 关播报时 `SyncServer::cmdTts` 直接回 `{"ok":1,"skip":1}`，不调 aplay
- UI：语音页「语音设置」按钮展开一行（勾选 + 滑块 + 完成），**不用弹窗**（linuxfb）

### 15.3 阈值 / 布防三端同步

```
DataSource::setThresholds(s,f,r)
  ├─ SettingUtil::set(alarm.smoke.v / flame.v / rain.v)
  ├─ SensorHub::setThresholds(...)        // OLED/采集线程判定镜像
  ├─ emit settingChanged("threshold","s,f,r")   // 设置页 spinbox 刷新
  └─ isRemote() → pushSetting(...)        // PC → 板端

DataSource::setArm(on)
  ├─ SettingUtil::set("arm.enable")
  ├─ emit settingChanged("arm.enable", ...)     // 设置页开关即时跟随
  └─ isRemote() → pushSetting(...)
```

三处入口（红外键 7 / 小程序 `arm` 命令 / 设置页开关）**全部走这两个方法**，
任何一端改动，另一端界面立即刷新——不再有"有时同步有时不同步"。

**report 增加字段**：`servo`（0/90）、`thS/thF/thR`（当前阈值）、`relay1/relay2`（两路继电器）。

### 15.4 微信小程序侧（13 项 + 五态）

- **13 项实时数据**：温度/湿度/光照/烟雾/火焰/人体/距离（7 传感）+ LED/风扇/蜂鸣器/T1/T2/舵机（6 设备）
- **连接五态**：`auto`（等待首次连接）/`online`/`connecting`/`offline`/`down`（服务异常，即连上 EMQX 但板端没数据）
- **回调多播**：`mqtt-client` 的 `onReport/onStatus` 必须支持多个订阅者（控制台和环境页都订阅）；
  单回调会被后加载页面覆盖，表现为"切页后数据不更新/点刷新没反应"
- **阈值输入**：编辑期间设 `editingTh`，不接受每秒 report 覆盖（否则输入框被重置成"改不动"）
- **报警记录**：板端推送 `alarm_list`（8 条/页），小程序删除/清空走后端 `req`

### 15.5 登录首帧优化

`MainWin` 构造要同步建 7 个页面（板端 3~5 秒）。原来在"登录成功"时 `new MainWin()` → 点确定卡死。
改为**登录页显示 800ms 后预建**（用户输密码期间完成），登录成功只剩 `applySession() + show()`。

### 15.6 单路互斥（视频）

i.MX6ULL 的 CMA 已占 128MB、32 位 vmalloc 空间不足，**两路同时采集会 OOM**。
`MonitorController::setEnabled` 开新通道前先 `stopThread` 关掉其他所有通道；
UI 保留 4 通道按钮 + 单画面/四画面切换，切换即互斥。
