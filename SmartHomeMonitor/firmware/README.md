# ESP-01S 固件：编译与烧录

ESP-01S 作为 MQTT 桥接，把开发板 UART 的传感器 JSON 转发到 EMQX Cloud，把微信小程序的控制指令透传给开发板。

```
微信小程序 --WSS/8084--> EMQX Cloud <--MQTT TLS/8883-- ESP-01S <--UART--> i.MX6ULL
```

---

## 一、致命坑位（踩过的，别再踩）

| # | 坑 | 现象 | 结论 |
|---|---|---|---|
| 1 | **EMQX Cloud 不开 1883** | ESP 一直重连、EMQX 控制台看不到设备 | Serverless 版只开 **8883(TLS)** 和 **8084(WSS)**。固件必须 `WiFiClientSecure` + `setInsecure()` + 端口 8883。已实测：1883 CLOSED / 8883 OPEN / 8084 OPEN |
| 2 | **TLS 默认缓冲区 OOM** | 烧完反复重启（boot loop） | ESP-01S 只有 80KB 堆，BearSSL 默认 16KB rx buffer 会撑爆。必须 `setBufferSizes(1024, 512)` |
| 3 | **GitHub 下工具链龟速** | `core install` 卡在 3% 然后 `context canceled` | 用 `https://gh-proxy.com/` 前缀手动下 5 个包，解压到 `%LOCALAPPDATA%\Arduino15\packages\esp8266\`，`arduino-cli` 会自动识别 |
| 4 | **GPIO0 必须接 GND** | `Failed to connect to ESP8266: Timed out waiting for packet header` | 这是「不在烧录模式」，不是坏了。断电 → GPIO0 接 GND → 上电 → 再烧 |
| 5 | **CH340 的 3.3V 带不动** | 烧录能过，一拔 GPIO0 运行 CH340 就从系统消失（`Status Unknown`） | **实测确认**。ESP8266 开 WiFi 峰值 400mA，CH340 的 3.3V LDO 只有 ~100mA。对照实验：GPIO0 接 GND（bootloader，WiFi 关，70mA）→ CH340 稳定 30s；拔掉 GPIO0（正常运行）→ 立刻掉线。解法：ESP 改由开发板 3.3V 供电，**CH340 的 3.3V 悬空** |
| 6 | **中文 SSID** | 烧录成功但连不上 WiFi | ESP8266 对中文 SSID 支持不稳。连不上就把热点名改英文 |
| 7 | **只支持 2.4GHz** | 同上 | 手机热点必须开 2.4GHz。iPhone 要打开「最大兼容性」 |
| 8 | **两个 3.3V 源不能并联** | CH340 完全消失、设备异常 | ESP 由开发板供电时，CH340 的 3.3V 必须悬空，否则互灌顶死 LDO |
| 9 | **拔线≠重启** | 串口 0 字节，误以为固件坏了 | ESP8266 每次上电都会吐 bootloader 字节。0 字节 = 根本没重启过。改 GPIO0 后必须**断电再上电** |

---

## 二、接线（烧录模式）

| CH340 | ESP-01S | 说明 |
|---|---|---|
| 3.3V | VCC | **严禁 5V** |
| 3.3V | CH_PD / EN | 必须拉高 |
| GND | GND | |
| **GND** | **GPIO0** | **仅烧录时接，烧完必须拔** |
| TX | RX | 交叉 |
| RX | TX | 交叉 |

---

## 三、烧录

双击 `flash.bat`（先确保 GPIO0 接 GND 并重新上电），或手动：

```bat
set CLI="D:\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"

rem 编译
%CLI% compile --fqbn esp8266:esp8266:generic ^
  --output-dir "D:\Graduation_project\_esp8266_pkgs\build" ^
  "D:\Graduation_project\SmartHomeMonitor\firmware\esp01s_mqtt_bridge"

rem 烧录
%CLI% upload -p COM11 --fqbn esp8266:esp8266:generic ^
  --input-dir "D:\Graduation_project\_esp8266_pkgs\build"
```

成功标志：

```
Chip is ESP8266EX / MAC: 8c:8c:29:a3:84:c9
Auto-detected Flash size: 1MB
Wrote 351048 bytes at 0x00000000
Hash of data verified.
```

烧完 **拔掉 GPIO0→GND**，重新上电。

---

## 四、验证（双向）

```bat
"C:\Users\鱼海疯\.workbuddy\binaries\python\envs\net\Scripts\python.exe" ^
  "D:\Graduation_project\SmartHomeMonitor\firmware\verify_esp01s.py"
```

脚本跑两段：

| 阶段 | 方向 | 做法 |
|---|---|---|
| 1 | 下行 | paho 往 `smh/dev001/cmd` 发 6 条 `{"dev":"relay","val":1}`，看串口是否回显 |
| 2 | 上行 | 往串口写 2 条 report JSON，看本机 MQTT 是否收到 |

**实测通过（2026-12-04 13:58）**：

```
[下行] 发送 6，串口回显 6   PASS
[上行] 写入 2，report 收到 2  PASS
>>> 双向链路全部打通 <<<
```

小程序真机（模拟器）实测同样通过：点灯/风扇/蜂鸣器各开关，串口逐个捕获：

```
{"dev":"relay","val":1}   {"dev":"relay","val":0}
{"dev":"fan","val":1}     {"dev":"fan","val":0}
{"dev":"buzzer","val":1}  {"dev":"buzzer","val":0}
```

**协议以 `docs/DESIGN.md §11.2` 为唯一标准**，小程序侧已完全一致，不要自行改字段名。

### 心跳行解读（'#' 开头，开发板端必须丢弃）

```
#HB up=117s w=3 m=1 rssi=-45 heap=37264
       ↑     ↑   ↑     ↑          ↑
    运行秒数  │   │   信号dBm   剩余堆
          WiFi MQTT
```

| 字段 | 含义 |
|---|---|
| `up` | 运行秒数，数值持续增长 = 没在重启 |
| `w` | WiFi 状态，**3 = 已连接**，6 = 已断开，0 = 空闲 |
| `m` | MQTT 是否连接，1 = 已连 |
| `rssi` | 信号强度，-40 很好，-70 偏弱，-90 危险 |
| `heap` | 剩余内存，正常 37KB 左右，掉到 10KB 以下会不稳 |

另有 `#WIFI OK ip=... rssi=...` 和 `#MQTT OK` 两个事件行。

也可以直接看 EMQX Cloud 控制台 → 监控 → 客户端，`dev001` 在线即成功。

---

## 五、接入开发板 UART2（已验证通过）

ESP-01S 从 CH340 挪到开发板后，CH340 就可以收起来（只在改固件时临时接回）。

### 接线

| ESP-01S | 开发板 | 说明 |
|---|---|---|
| VCC | 3V3 | 3.3V，**严禁 5V** |
| CH_PD | 3V3 | 使能 |
| GND | GND | 共地 |
| TX | **UART2_RXD** | 交叉 |
| RX | **UART2_TXD** | 交叉 |

两边都是 3.3V 电平，直连，不需要电平转换。GPIO0 悬空。

### 实测比对（EBF6ULL S1 Mini + Debian 4.19.35）

```
/dev/ttymxc0  →  UART1，系统调试串口（console=ttymxc0）
/dev/ttymxc1  →  UART2，接 ESP-01S
```

引脚复用确认（`/sys/kernel/debug/pinctrl/*/pinmux-pins`）：

```
pin 37 (MX6UL_PAD_UART2_TX_DATA): 21e8000.serial — group uart2grp
pin 38 (MX6UL_PAD_UART2_RX_DATA): 21e8000.serial — group uart2grp
```

**UART2 没有被 RGB LCD 占用**，设备树已启用，开箱可用。

### 板上验证（零代码，纯 shell）

```bash
# 1. 配置串口
stty -F /dev/ttymxc1 115200 cs8 -cstopb -parenb raw -echo

# 2. 看 ESP 心跳（证明 ESP -> 开发板 方向通）
timeout 10 cat /dev/ttymxc1 | strings | head
#   #HB up=240s w=3 m=1 rssi=-38 heap=37264

# 3. 上行：写传感器 JSON（小程序立刻显示）
printf '{"t":26.5,"h":58,"smoke":0,"fire":0,"rain":0,"dist":130,"arm":1,"alarm":0}\n' > /dev/ttymxc1

# 4. 下行：后台读，然后小程序点开关
timeout 20 cat /dev/ttymxc1 > /tmp/uart_dump.txt &
#   {"dev":"relay","val":1}
```

### 实测结果（2026-12-04 14:15）

| 方向 | 结果 |
|---|---|
| 上行 开发板→ESP→EMQX→PC | 写 2 条 report 收到 2 条 **PASS** |
| 下行 PC→EMQX→ESP→开发板 | 发 2 条指令开发板读到 2 条 **PASS** |
| 心跳 | `up=240s w=3 m=1 rssi=-28~-38 heap=37264`，零重启 |

### 注意

- 串口空闲时会读到 `ff ff ff`，这是 UART 无信号时的噪声，用 `strings` 或按 `#`/`{` 过滤即可
- 开发板**没有装 python3**，要写脚本需先 `apt install python3`
- `/dev/ttymxc1` 属组是 `dialout`，非 root 用户要 `usermod -aG dialout <user>`

## 六、当前参数

| 项 | 值 |
|---|---|
| WiFi | 犇骉 / yhf88888 |
| MQTT | a17e8e11.ala.cn-shenzhen.emqxsl.cn : **8883 (TLS)** |
| 账号 | device / 0606 |
| clientId | dev001 |
| Topic | `smh/dev001/report`（上行）/ `cmd`（下行）/ `cfg`（配置） |
| Flash | 1MB，`eesz=1M64`（编译默认） |

编译资源占用：RAM 28796/80192 (35%)、IRAM 60083/65536 (91%)、Flash 351048/1048576 (33%)。

> IRAM 已到 91%，后续固件别再加重量级功能（如 OTA、HTTPS 客户端），容易超限。
