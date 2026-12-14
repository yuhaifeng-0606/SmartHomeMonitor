# 板端 ↔ PC 端 数据同步（SYNC）

> 解决现象：PC 端启动后主控卡片全是 `--`、环境监测全「离线」、报警查询「共 0 条」，
> 明明板子上一直在采集、一直在报警。
>
> 根因：**两端各跑一份程序、各有一个 `smarthome.db`，中间没有任何通信。**
> PC 上没有 GPIO，`SensorBus::init()` 必然失败，采集线程读不到值 → 界面只能显示空。
> 设置页里能看到的 `1.80 / 1.50 / 1.50` 不是板子给的，是 `schema.sql` 的种子数据
> 写进了 PC 本地库 —— 看起来像"同步了"，其实是最容易误导人的那种巧合。

---

## 1. 角色与拓扑

```
   ┌──────────────────────────────┐            ┌──────────────────────────────┐
   │  板端 i.MX6ULL 192.168.14.99 │            │  PC 端 Windows 192.168.14.51 │
   │                              │            │                              │
   │  SensorHub ──采集──> SensorBus│            │  RemoteClient                │
   │      │                       │   TCP      │      │                       │
   │      ├──> AlarmController    │  9500      │      ├──> sampleReady ──> 主控页│
   │      │        │              │ <────────> │      │                  环境页│
   │      │        └──> t_alarm   │  行式 JSON │      └──> 写本地 t_alarm    │
   │      └──> SyncServer (监听)  │            │                    t_record    │
   │                              │            │          │                   │
   │  bin/smarthome.db  ← 真身    │            │  bin/smarthome.db ← 镜像      │
   └──────────────────────────────┘            └──────────────────────────────┘
```

- **板端 = 数据源**：唯一的"真身"库，采集、判报警、落库都在这里。
- **PC 端 = 客户端**：本地库是板端库的**镜像**，只为让现有页面（读本地库的）零改动复用。
- 板端开 `QTcpServer`、PC 端做 `QTcpSocket` 客户端。反过来（PC 监听）也能做，
  但设备等上位机连是监控类系统的常规关系，且板端监听后 `telnet .99 9500` 就能验活。

---

### 1.1 地址与端口从哪来（局域网换了怎么办）

**不在代码里硬编码。** 全部来自 `config/network.ini`：

- 板端：`/root/SmartHomeMonitor/bin/config/network.ini`
- PC 端：`bin\config\network.ini`（与 exe 同级）

```ini
[sync]
host=auto          ; auto = 启动时 UDP 广播找板子；也可填 192.168.14.99
port=9500          ; PC 端要连的端口
listenPort=9500    ; 板端监听端口（必须与 port 一致）
autoDiscover=1     ; 允许广播发现（设为 0 则只用手填地址）
fallbackHost=192.168.14.99
```

**优先级**：`config/network.ini` > `t_setting`（界面改值时写的镜像）> 内置默认。

> 为什么 ini 优先于数据库：老版本把 `192.168.14.99` 写进了 `t_setting` 种子，
> 如果数据库优先，你在 ini 里填的 `auto` 会被那个旧值永久盖掉，
> 现象是"改了配置文件没反应"——这种坑最难查，所以直接把真相源定成文件。

界面「系统设置 → 数据同步」改的值会**同时写回 ini**（`NetConfig::save`），
所以"手改文件"和"界面里改"完全等价，随便用哪个。

#### 三种"局域网变了"的场景

| 场景 | 现象 | 处理 |
|---|---|---|
| 路由器换了 / DHCP 给板子重新分配 IP | PC 一直"未连接" / `Connection refused` | `host=auto` 时**自动广播发现**：连不上 3 次后发一次广播，找到就切过去并写回 ini，**不用人管** |
| 换网段（`192.168.14.x` → `192.168.1.x`） | 同上 | 同上。广播按**每张网卡的子网广播地址**逐张发（`ip \| ~netmask`），不依赖路由器的 `255.255.255.255` 转发 |
| 改端口 | 板端在 A 端口监听、PC 在连 B 端口 | 板端：改 `listenPort` → `systemctl restart smarthomemonitor`<br>PC：改 `port` → 点「立即连接」**（不用重启程序）** |

#### 一条命令看清"现在到底连哪"

```bash
./SmartHomeMonitor --netinfo
```

```text
ini        : /root/SmartHomeMonitor/bin/config/network.ini
host config: auto  (auto)
resolved   : 192.168.14.99:9500
source     : discovery
listenPort : 9500
discovery  : on   udp 9501
fallback   : 192.168.14.99
localIp    : 192.168.14.99
```

> 标签故意用 ASCII：Windows 控制台是 GBK、Linux 是 UTF-8，
> 中文标签必然有一端乱码，排障工具的输出不该被编码问题干扰。

`source` 只有三种：`config`（手填了 IP）/ `discovery`（广播找到）/ `fallback (…)`（没找到，用兜底地址）。
排查"为什么连不上"时先看这一行，能直接区分是"地址错了"还是"网络不通"。

#### 广播发现协议（UDP 9501，与 TCP 9500 分开）

```text
PC → 广播：  SMARTHOME_DISCOVER/1
板端 → 单播：{"ev":"hello","proto":1,"port":9500,"ip":"192.168.14.99","name":"i.MX6ULL-SmartHome"}
```

- 用 UDP 而不是"让用户先 ping 一下"：换 IP 后只要还在同一广播域，PC 就能自己找回来。
- 回包带 `ip` 字段，而不靠"回包的源地址"：板子上有 eth0 / wlan0 两张网卡，
  源地址可能是 NAT 后的地址；板端按"回包要走的那张网卡"算地址，比让 PC 猜可靠。
- 板端 UDP 监听起不来**不影响** TCP 服务（只是自动发现用不了，手填 IP 照样连）。

#### 改端口实测（2026-12-08）

```text
# 板端：ini 里 listenPort=9500 → 9600，重启服务
journalctl: [同步] 同步服务已启动，监听 0.0.0.0:9600（协议 v1）
netstat   : tcp6 :::9600 LISTEN  2714/SmartHomeMonitor

# PC 端：什么都没改（host=auto，ini 里 port 还写着 9500），直接启动
板端日志  : [同步] 收到广播发现请求（来自 192.168.14.51），已回 192.168.14.99:9600
            [同步] 客户端接入 ::ffff:192.168.14.51:54705（当前 1 个）
```

结论：**改端口只需要动板端一个文件 + 重启服务，PC 端零配置**——
广播回包里带的就是板端实际监听的端口，不是配置里写死的那个。

## 2. 为什么是 TCP + 行式 JSON（不是 MQTT、不是直接拷库）

| 方案 | 结论 | 理由 |
|---|---|---|
| **TCP 行式 JSON** | ✅ 采用 | 零依赖；板端 `telnet 192.168.14.99 9500` 手敲 `PING` 就能排查，不用装任何工具（板子上连 `sqlite3` CLI 都没有） |
| MQTT | ❌ | 要在板子上多跑一个 broker（或依赖外网 broker），单核 528MHz 内存紧张；项目演示时多一个失效点 |
| rsync/cp 拷 db 文件 | ❌ | 拷过来是 WAL 模式的库（`-wal` 4MB），PC 端旧版 `sqlite3.lib` 不认 WAL 头（第 18/19 字节 = 2/2），读出来是空表 |
| PC 直接挂板子 NFS 读库 | ❌ | 两个进程同时写同一个 SQLite 文件，锁冲突直接坏库 |

---

## 3. 协议

一行一条消息，UTF-8 + `\n`。定义唯一来源：`core/syncprotocol.h`（两端 include 同一份）。

### 3.1 客户端 → 服务端

| 命令 | 作用 |
|---|---|
| `PING` | 探活 |
| `SNAP` | 立即要一帧快照 |
| `ALARMS?since=<id>&limit=<n>` | 增量拉报警（`id > since`，按 id 升序） |
| `RECORDS?since=<id>&limit=<n>` | 增量拉录像记录 |
| `SETTINGS` | 拉板端全部 `t_setting` |
| `CTRL?pin=<name>&val=<0\|1>` | 控制蜂鸣器/LED/风扇/继电器 |
| `SERVO` | 舵机 0°↔90° 往返 |
| `SET?key=<k>&val=<v>` | 改板端一条配置（阈值/布防） |
| `DEL?table=<alarm\|record>&id=<n>` | 删板端一条记录 |
| `DELRANGE?table=<alarm\|record>&begin=<t>&end=<t>` | 按时间段删板端记录 |
| `REC` / `RECSTOP` | 让板端开始/停止录音（语音上行） |
| `TTS?rate=<n>&data=<base64>` | 板端播放一段 PCM（语音播报） |
| `CHAT?type=<asr\|reply\|state\|error>&text=<urlenc>` | 对话状态/文本回传板端语音页 |
| `USER?account=<url>&md5=<md5>&name=<url>` | 注册用户同步（PC 注册 → 板端写库并广播） |
| `TIME?epoch=<sec>` | 把 PC 的 UTC 秒数写入板端（板端 RTC 无电池、无外网 NTP，开机时钟必错） |
| `BYE` | 主动断开 |

`pin` 名字：`buzzer` / `led` / `fan` / `relay1` / `relay2`。

> **★ 读行上限 512KB**：`TTS` 一条命令实测 118KB（2.8 秒语音的 base64），
> 板端 `SyncServer::onReadyRead` 的缓冲上限必须 ≥512KB。
> 早期设 8192 字节时会把这行反复清空，表现为**板端永远没有声音**。

### 3.2 服务端 → 客户端

| 事件 | 何时发 |
|---|---|
| `{"ev":"snap", ...}` | 连接建立时立即发一帧；之后每 1s 广播 |
| `{"ev":"alarms","rows":[...],"maxId":N}` | 响应 `ALARMS`；新报警时也主动单推一条 |
| `{"ev":"records","rows":[...],"maxId":N,"idsAll":[...]}` | 响应 `RECORDS`；`idsAll` 是板端 id 全集，用于客户端对账（见 §4.6） |
| `{"ev":"record_del","ids":[...]}` | 板端删了录像（触摸屏删除 / 收到某台 PC 的 `DEL`）→ 广播给所有 PC |
| `{"ev":"settings","kv":{...}}` | 响应 `SETTINGS` |
| `{"ev":"ctrl"/"servo"/"set"/"del","ok":0\|1}` | 动作应答 |
| `{"ev":"audio","data":<base64>}` / `{"ev":"audio-end"}` | 板端录音流（语音上行） |
| `{"ev":"tts","ok":0\|1[,"skip":1]}` | 响应 `TTS`（`skip=1` 表示播报已关闭，未发声） |
| `{"ev":"user","account":...,"md5":...,"name":...}` | 新用户注册后广播（两端账号同步） |
| `{"ev":"time","ok":0\|1}` | 响应 `TIME`；成功后板端已 `settimeofday` 并回写 RTC |
| `{"ev":"setting","key":...,"val":...}` | 板端配置变更广播（布防/阈值等）；PC 收到**只应用、不回推** |

### 3.3 快照字段（短名，省流量）

```json
{"ev":"snap","ok":1,"t":1733630000000,
 "dht":1,"temp":26,"hum":73,
 "ads":1,"smoke":0.177,"flame":2.104,"rain":3.201,"light":1.522,
 "dist":45.2,"distOk":1,"pir":1}
```

每帧约 160 字节，1s 一帧 ≈ **13 MB/天**。

---

## 4. 关键设计取舍

### 4.1 模式自动判，不做开关

`DataSource::start()` 里：

```cpp
const bool hw = SensorBus::init();   // PC 上必失败
m_remote = !hw;
```

- 成功 → 本机模式：起 `SensorHub` 采集 + 起 `SyncServer` 对外服务
- 失败 → 远程模式：起 `RemoteClient` 连 `t_setting` 里的 `sync.host:sync.port`

同一份 exe 拷到板子和 PC 上都能直接用，**不用改配置、不用加命令行参数**。
比看 `Q_OS_*` 或平台名猜要可靠 —— "能不能打开 /dev/mem" 才是硬判据。

### 4.2 引入 `DataSource` 门面，视图层只认它

原来 `DashboardView` / `EnvView` 直接连 `SensorHub`，PC 上永远连不到硬件。
现在两者都连 `DataSource`：

```
DataSource::sampleReady  ←─本机──  SensorHub::sampleReady
                         ←─远程──  RemoteClient::sampleReady
DataSource::setPin(gpio, on) ──本机──> SensorBus::setPin
                             ──远程──> CTRL 命令 → 板端 SensorBus::setPin
```

好处：**渲染逻辑、按钮函数体两端完全同一份代码**，不用在每个页面里写 `if (有硬件)`。

### 4.3 `setPin` 的语义约定：`on = true` 表示"设备动起来"，不是电平

蜂鸣器是**低电平触发**（写 0 才响），LED/风扇/继电器是**高电平有效**。
如果让界面层记这个，PC 端就得知道板子上哪个脚是高有效 —— 这是典型的耦合泄漏。

所以极性翻译只做一次，放在 `DataSource::setPin()`：

```cpp
const bool level = (gpio == SensorBus::PinBuzzer) ? !on : on;
```

远程模式下发给板端的是**语义值**，由板端 `SyncServer::cmdCtrl` 再翻一次电平。

### 4.4 增量同步靠"本地 maxId 当游标"

- 连上时：`m_alarmSince = AlarmModel().maxId()`，只拉比它大的
- 每批拉 200 条，若满 200 且板端 `maxId` 还更大，继续拉下一批
- 板端新报警时主动单推一条（`AlarmController::newAlarm → SyncServer::onNewAlarm`），
  所以稳态下不需要每秒轮询 `ALARMS`

不做"发 0 全量"的原因：板子跑久了 `t_alarm` 上万行，每次重连全量拉会把单核板子拖住好几秒。

### 4.5 导入保留板端 id（`INSERT OR REPLACE`）

`AlarmModel::importRow` 直接指定主键 `id`。这样：

- 两端 id 一一对应，`since` 游标才有意义
- 板端改了处置状态（`status/handle_by`），下次同步会**覆盖刷新** PC 端那一行
  （否则 PC 端永远显示"未处理"）

### 4.6 删除必须落到板端

远程模式下 PC 端是镜像。如果删除只在本地生效，下次同步又会把记录拉回来 ——
用户看到的现象是"**删了又自己回来了**"。所以 `AlarmView` / `PlaybackView` 的
单条删和时段删都先发 `DEL` / `DELRANGE` 给板端，再删本地镜像行。

板端 `DELRANGE record` 会**连文件一起删**（文件在 `/mnt/nas`，PC 端 `QFile::remove` 必然失败）。
PC 端本地删行时**不**尝试删文件（那条路径属于板子）。

#### 4.6.1 反向：板端删了，PC 怎么知道（2026-12-11 修）

上面只说 PC→板端方向。**反方向原来没人管**：板端（触摸屏）删记录既不通知 PC，
增量同步又只增不减（游标 `maxId` 只会变大），结果是两端页面条数**永远对不上** ——
现场实测：板端只剩 1 条、PC 还列着 3 条，且那 3 个文件已被板端删掉，PC 上全显示"文件缺失"。

两个机制兜住：

| 机制 | 触发 | 做法 |
|---|---|---|
| **删除广播** | 板端删除记录（本机触摸屏 / 收到 PC 的 `DEL`） | `SyncServer::broadcastRecordDeleted(ids)` 推 `{"ev":"record_del","ids":[...]}`；PC 端 `handleMessage` 收到后只删本地镜像行 |
| **全量对账** | 每次 `RECORDS` 响应 | 响应带 `idsAll`（板端 id 全集）；PC 端 `RecordModel::removeNotIn(idsAll)` 删掉自己多出来的行。覆盖"板端先删、PC 后连"的离线场景 |

- 两条路径都**只删 DB 行**，不在客户端删文件（文件归板端管）。
- 对账是幂等的：没有多余行时 `removeNotIn` 返回 0，不产生日志噪音。

### 4.7 阈值/布防要推给板端

PC 设置页改阈值 → 必须 `SET` 给板子。否则"PC 上设了 1.00 却按 1.80 判定"，
是个完全无法解释的现象。`SettingView::onSave()` 里 `DataSource::pushSetting()` 发。

#### 4.7.1 反方向：板端改的也要广播给 PC（2026-12-11 修）

原来只有 PC→板端一条腿，板端改的配置（触摸屏改布防 / 小程序下发 / 另一台 PC 的 SET）
**不通知其他 PC**，于是三端状态各说各话：

| 操作来源 | 修复前 | 修复后 |
|---|---|---|
| 板端改布防 | 只有小程序能看到（靠 report 的 `arm` 字段），PC 设置页停在旧值 | 板端 emit `settingChanged` → `SyncServer::broadcastSetting` → PC 立即刷新 |
| 小程序改布防 | 只有板端变，PC 不动 | 同上（MqttBridge → `DataSource::setArm` → 广播） |
| PC 改布防 | 板端 `cmdSet` 只写库：**板端界面不刷新、也没有广播** | 板端走 `DataSource::applyRemoteSetting`（写库 + 镜像 + emit + 广播） |

两个关键约定：

- **`applyRemoteSetting()` 只应用、不回推**。否则 PC 推板端 → 板端广播回 PC → PC 又推 → 回环。
- 阈值广播用聚合 key `"threshold"`，值是 `"烟雾,火焰,雨滴"` 三值逗号串；
  PC 的 `SET` 仍是单 key 一条，板端收到后按三项当前值重算镜像。

### 4.8 `sync.*` 配置不被反向覆盖

板端下发 `SETTINGS` 时，客户端跳过 `sync.` 前缀 —— 那是本机配置（板子地址/端口），
被板端覆盖会导致"自己改自己的地址"。

### 4.9 板端时钟靠 PC 校准（2026-12-11 加）

板端 `RTC time` 实测是 **1970-01-01**（RTC 无电池/未初始化），`timedatectl` 报
`System clock synchronized: no`，而且**访问不到外网 NTP**（`ping ntp.aliyun.com` 超时）。
结果每次开机时钟都错，现场实测偏 **5h24m**：录像文件名 `ch1_20261211_100845.mkv`
和 `t_record.start_time` 全都是错的，两端显示的时间互相一致、但都不是北京时间。

做法：`RemoteClient::requestInitialSync()` 每次连上都发 `TIME?epoch=<UTC 秒>`，
板端 `SyncServer::cmdTimeSync()` 执行 `settimeofday()` 并 `hwclock -w` 回写 RTC。
PC 端自己不发也不处理（`Q_OS_WIN` 分支直接回 `ok=0`）。

> 注意：**历史记录不会回改**。校时前录的片段，文件名与记录时间仍是旧值，
> 需要正确时间就删掉重录。

---

## 5. 现场排查手册

### 5.1 先确认链路（不用开 PC 端程序）

```bash
# 在 PC 的 Git Bash 里
telnet 192.168.14.99 9500
PING
# 期望：{"app":"SmartHomeMonitor","ev":"pong","ok":1,"ts":...,"ver":1}

SNAP
# 期望：{"ads":1,"dht":1,"dist":45.2,...,"ev":"snap","ok":1}

ALARMS?since=0&limit=5
# 期望：{"ev":"alarms","maxId":N,"ok":1,"rows":[...]}
```

`telnet` 连不上 → 板端程序没跑 / 没起 SyncServer / 防火墙。

### 5.2 板端看有没有在监听

```bash
netstat -lntp | grep 9500
# 期望：tcp 0 0 0.0.0.0:9500 0.0.0.0:* LISTEN <pid>/SmartHomeMonitor
tail -f /root/SmartHomeMonitor/bin/app.log   # 或 journalctl
# 期望：同步服务已启动，监听 0.0.0.0:9500（协议 v1）
```

### 5.3 PC 端看连接状态

系统设置 → 底部「数据同步」分组：

- 数据来源：`板端 192.168.14.99:9500`（绿）/ 灰（未连）
- 状态：`已连接 192.168.14.99:9500` / `未连接：Connection refused` / `重连中 …`

按钮「立即连接」会先存 `sync.host/sync.port` 再重连，**不用重启程序**。

### 5.4 常见现象对照

| 现象 | 原因 | 处理 |
|---|---|---|
| PC 全 `--`，设置页阈值却正常 | 没连上板子（阈值是本地种子数据） | 看「数据同步」分组状态；`telnet` 验活 |
| 一直 `重连中` | 板子 IP 变了 | `host=auto` 会自动广播发现并写回 ini；也可手改 ini 或设置页 |
| 报警查到了但"处理"改不动 | `importRow` 用 `OR REPLACE`，板端状态会覆盖回来 | 这是预期行为：处置要在板端做，或后续加"PC 处置回推" |
| 删了又回来 | 删除没发到板端 | 已修：远程模式下先 `DEL` 再删本地 |
| PC 端能控制但灯不亮 | 板端 `SensorBus::isReady()` 为假 | `tail` 板端日志看 `GPIO 未初始化` |

### 5.5 录像到底写到哪儿了（存储挂载排查）

```bash
# 板端：一条命令看清落点（kind 必须是 nas）
cd /root/SmartHomeMonitor/bin && QT_QPA_PLATFORM=offscreen ./SmartHomeMonitor --storage
#   kind      : nas        ← 对着呢
#   record    : /mnt/nas/record
#   degraded  : no
#   localize  : /mnt/nas/record/ch1_test.mkv -> D:/Graduation_project/SmartHomeData/record/ch1_test.mkv
#   RESULT    : PASS

# 挂载本身
grep ' /mnt/nas ' /proc/mounts          # 有这一行才算真挂上
/usr/local/sbin/nas-mount.sh --test     # 诊断 + 写 4MB 测速
systemctl status smarthome-nas          # 开机挂载是否成功

# 端到端实证：录 6 秒，然后去 PC 的 D:\Graduation_project\SmartHomeData\record 找同名 .mkv
cd /root/SmartHomeMonitor/bin && QT_QPA_PLATFORM=offscreen ./SmartHomeMonitor --recordtest

# PC 端服务在不在
D:\项目项目\SmartHomeMonitor\tools\nfs\start-nfs.bat -status
```

| 现象 | 原因 | 处理 |
|---|---|---|
| `kind : local` + 日志 `NAS 未挂载` | PC 端 NFS 没起 / PC 关机 | `start-nfs.bat` 起服务；板端 `nas-mount.sh --test` |
| `/mnt/nas` 报 `Input/output error` | 挂载项还在但服务端已换/已停 | `umount -f -l /mnt/nas` 后 `nas-mount.sh` 重挂 |
| 板端日志 `尝试挂 PC(::ffff:...)` 一直失败 | IPv4-mapped 地址还没剥前缀（老版本） | 已修：`tryMountPcShare` 与脚本各剥一次 |
| 录像突然全跑到 `<exe>/record` | NAS 掉线触发降级，`degraded=yes` | 恢复后 `systemctl restart smarthome-nas`；主程序 60 秒后也会自己重挂 |

---

## 6. 涉及文件

| 文件 | 作用 |
|---|---|
| `core/netconfig.h/.cpp` | **地址/端口唯一出口**：`config/network.ini` 读写 + UDP 广播发现 + `--netinfo` |
| `core/storagepath.h/.cpp` | **存储落点唯一出口**：NAS → U 盘 → 本机 三级降级 + `--storage` + 板端路径映射 |
| `net/nas-mount.sh` | 板端挂 PC 共享目录到 `/mnt/nas`（DESIGN §3.6），带 ping 预检/3 次重试/探针 |
| `net/systemd/smarthome-nas.service` | 开机先挂 NAS 再启动采集（oneshot，`Before=smarthomemonitor`） |
| `tools/nfs/WinNFSd.exe` + `start-nfs.bat` | PC 端 NFS 服务端：把 `D:\Graduation_project\SmartHomeData` 以 `/nas` 导出（免装驱动/免认证） |
| `core/syncprotocol.h` | 协议常量（含 `DiscoveryPort=9501`）+ `SensorSample` JSON 序列化（两端共用） |
| `core/syncserver.h/.cpp` | 板端 TCP 服务（监听/命令分发/1s 广播/远程动作落到 GPIO） |
| `net/remoteclient.h/.cpp` | PC 端客户端（连接/重连/收包/写本地库/发远程动作） |
| `core/datasource.h/.cpp` | **门面**：自动判模式，统一 `sampleReady` / `setPin` / `servoToggle` |
| `model/alarmmodel.*`、`model/recordmodel.*` | 各加 `querySince(maxId)/maxId/importRow` |
| `view/dashboardview.cpp`、`view/envview.cpp` | `SensorHub` → `DataSource` |
| `view/alarmview.cpp`、`view/playbackview.cpp` | 删除时远程模式下先发板端 |
| `view/settingview.cpp` | 动态建「数据同步」分组；保存时把阈值推给板端 |
| `main.cpp` | `DataSource::start()` 替代原来的 `SensorHub::startHub()` 接线 |
| `SmartHomeMonitor.pro` | `QT += network` + 新文件 |
| `guide/schema.sql` | 新增 `sync.host`(192.168.14.99) / `sync.port`(9500) |

---

## 7. 已知限制（写在"不足与改进"章节里）

1. **明文、无鉴权**：内网教学环境够用；对外网要做的话得加 token 或换 TLS。
2. **PC 端处置报警不回推**：PC 上点"已处理"只改本地，下次同步会被板端覆盖。
3. **广播发现依赖同一广播域**：跨网段（不同 VLAN）或 AP 开了"无线客户端隔离"时，
   广播包到不了板子，只能手填 `host=192.168.14.x`（`--netinfo` 会显示"兜底"）。
4. **发现不做鉴权**：同一网段里任何人都能收到 `hello` 回包，知道板子在哪。
   内网教学环境可接受；要对外的话得关掉 `autoDiscover` 或加签名。
   正确做法是加 `HANDLE?id=&status=` 命令，本次未做。
3. **录像路径是板端路径**（`/mnt/nas/...`）—— **已解决（2026-12-08）**：
   `/mnt/nas` 在板子上挂的就是 PC 的共享目录，所以 PC 端用
   `StoragePath::localize()` 把 `/mnt/nas/record/x.mkv` 换成本机
   `D:/Graduation_project/SmartHomeData/record/x.mkv`，回放页直接本地打开，零拷贝。
   前提是 PC 端 ini 里 `[storage] nasLocal` 填对（`--storage` 会打印映射结果自检）。
4. **1s 一帧是固定节拍**：没做变化才发（delta）优化。

---

## 7. 回放两条铁律（2026-12-08）

| 规矩 | 为什么 | 代码位置 |
|---|---|---|
| **路径映射只在 PC 端做** | `/mnt/nas` 在板上就是可读的真实挂载点，映射成 `D:/Graduation_project/SmartHomeData/...` 板上根本打不开 | `core/storagepath.cpp` `localize()`：`#if !defined(Q_OS_WIN)` 直接返回原路径 |
| **播放失败必须出声** | 以前只 `qDebug`（Windows GUI 子系统还看不到），界面永远停在"正在播放 …"，用户判定"按钮没反应" | `PlaybackThread::errorOccurred` → `PlaybackView::onPlayError` 写进画面 |

### 列表"状态"列的含义

| 显示 | 含义 | 怎么办 |
|---|---|---|
| 已就绪 | `QFileInfo::exists(localize(path))` 为真 | 直接点播放 |
| 文件缺失（红字） | 记录在，文件不在 | PC：看 `D:\Graduation_project\SmartHomeData\record`；板端：`/usr/local/sbin/nas-mount.sh --test` |

### 同步是自动的

- 连上时补一次差量；之后 **每 30 秒** 拉一次 `ALARMS?since=` / `RECORDS?since=`
- 拉到新记录 → `recordsSynced` → 回放页自动 `refreshList()`（不用手点"刷新列表"）
- 每次切进回放页也会重刷（`showEvent`）

### 回放自检（不靠眼睛）

```bash
# 板端：证明能直接从 /mnt/nas 读
cd /root/SmartHomeMonitor/bin && QT_QPA_PLATFORM=offscreen ./SmartHomeMonitor --playtest /mnt/nas/record/ch1_xxx.mkv

# PC：证明能从共享目录读（也可以直接传 t_record 的 id）
./SmartHomeMonitor.exe --playtest 8
```

输出示例（两端一致）：

```text
recorded  : /mnt/nas/record/ch1_20261208_172219.mkv
playPath  : /mnt/nas/record/ch1_20261208_172219.mkv      <- 板端不再映射
exists    : yes
duration  : 4.094 s
frames    : 28
error     : (none)
RESULT    : PASS
```

### NAS"假活"怎么认

WinNFSd 空闲久了 TCP 连接会被回收：`/proc/mounts` 里挂载还在，但任何读操作都要卡到内核超时。
`nasWatch` 每 60 秒做一次 `timeout 5 ls <recordDir>` 真读探测，失败就连 `umount -f -l` 一起重挂。

```bash
timeout 10 ls /mnt/nas/record     # 挂住不返回 = 假活，得重挂
/usr/local/sbin/nas-mount.sh --umount && /usr/local/sbin/nas-mount.sh --test
```
