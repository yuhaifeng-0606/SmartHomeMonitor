#ifndef SYNCPROTOCOL_H
#define SYNCPROTOCOL_H

// ============================================================
//  SyncProtocol —— 板端 ↔ PC 端 数据同步协议（两端共用同一份定义）
//
//  ★ 为什么要有这个文件：
//     板端（i.MX6ULL）和 PC 端跑的是**同一份代码**，但角色不同：
//       板端 = 数据源（有 GPIO/传感器，负责采集、判定报警、落库）
//       PC 端 = 客户端（没有硬件，只负责显示与远程控制）
//     两端必须对"怎么问、怎么答"有完全一致的理解，所以协议常量与
//     JSON 序列化都放在这里，谁都不许各写一份。
//
//  ★ 传输形态：
//     TCP，明文，**一行一条消息**（UTF-8 + '\n' 结尾）。
//     选行协议而不是二进制的原因：板子是单核 528MHz，出问题时要能
//     直接 `telnet 192.168.14.99 9500` 手敲命令复现，二进制做不到。
//
//  ★ 命令表（客户端 → 服务端，都是单行）
//     PING                          探活，回 {"ok":1,"ev":"pong"}
//     SNAP                          要一帧当前传感器快照
//     ALARMS?since=<id>&limit=<n>   要 id 大于 since 的报警（增量同步）
//     RECORDS?since=<id>&limit=<n>  要 id 大于 since 的录像记录
//     SETTINGS                      要板端全部 t_setting 键值
//     CTRL?pin=<name>&val=<0|1>     远程控制引脚（buzzer/led/fan/relay1/relay2）
//     SERVO                         舵机 0°↔90° 往返
//     SET?key=<k>&val=<v>           改板端一条配置（阈值/布防）
//     DEL?table=<alarm|record>&id=<n>          删板端一条记录
//     DELRANGE?table=<alarm|record>&begin=<t>&end=<t>  按时间段删板端记录
//     BYE                           主动断开
//
//  ★ 为什么要 DEL / DELRANGE：
//     远程模式下 PC 端是板端库的"镜像"。如果删除只在 PC 本地生效，
//     下一次同步又会把记录拉回来 —— 用户看到的现象是"删不掉"。
//     所以删除必须落到板端，PC 本地跟着删。
//
//  ★ 服务端主动推送（服务端 → 客户端，连上就推，1s 一帧）
//     {"ev":"snap", ...}            传感器快照；客户端只看这个就够画界面
//
//  ★ 字段名一律短名（smoke 而不是 smokeVoltage）：
//     板子是 480x272 小屏 + 2M 内存，能省一个字节就省一个；
//     而且 1s 一帧 × 长期在线，流量是要算的（每帧约 160 字节 ≈ 13MB/天）。
// ============================================================

#include <QString>
#include <QJsonObject>
#include <QJsonValue>

#include "core/sensorbus.h"

namespace Sync {

// 默认端口。选 9500 的理由：避开 22(ssh)/111(rpcbind)/6000(uart_key_server)
static const quint16 DefaultPort = 9500;

// 局域网自动发现的 UDP 端口。
//   PC 广播 "SMARTHOME_DISCOVER/1" → 板端单播回 {"ev":"hello","port":9500,...}
//   用 UDP 而不是"让用户自己 ping"：换了路由器/DHCP 重新分配 IP 后，
//   只要还在同一个广播域里，PC 就能自己找回来。
static const quint16 DiscoveryPort = 9501;

inline QString discoveryProbe() { return QStringLiteral("SMARTHOME_DISCOVER/1"); }

// 协议版本。以后加字段改结构就 +1，客户端据此提示"板端程序太旧"
static const int ProtoVer = 1;

// 板端推送快照的间隔（ms）。1s 是权衡：
//   DHT11 本身 2s 才更新一次、ADS1115 1s 一次，再快也没有新信息；
//   1s 一帧对 528MHz 单核几乎无感（序列化 + 写 socket < 1ms）。
static const int PushIntervalMs = 1000;

// 客户端断线重连间隔（ms）
static const int ReconnectMs = 3000;

// 心跳超时（ms）：连续这么久没收到任何字节就认为链路死了
static const int HeartbeatTimeoutMs = 8000;

// ---- 命令字（别散落在各处写裸字符串，改一处全改）----
inline QString cmdPing()     { return QStringLiteral("PING"); }
inline QString cmdSnap()     { return QStringLiteral("SNAP"); }
inline QString cmdAlarms()   { return QStringLiteral("ALARMS"); }
inline QString cmdRecords()  { return QStringLiteral("RECORDS"); }
inline QString cmdSettings() { return QStringLiteral("SETTINGS"); }
inline QString cmdCtrl()     { return QStringLiteral("CTRL"); }
inline QString cmdServo()    { return QStringLiteral("SERVO"); }
inline QString cmdSet()      { return QStringLiteral("SET"); }
inline QString cmdDel()      { return QStringLiteral("DEL"); }
inline QString cmdDelRange() { return QStringLiteral("DELRANGE"); }
inline QString cmdBye()      { return QStringLiteral("BYE"); }
inline QString cmdTts()      { return QStringLiteral("TTS"); }   // 客户端→服务端：播一段 PCM
inline QString cmdUser()     { return QStringLiteral("USER"); }  // 客户端→服务端：注册用户同步
inline QString cmdTime()     { return QStringLiteral("TIME"); }  // 客户端→服务端：把 PC 时间写入板端（板端 RTC 无电池 + 无外网 NTP）
inline QString cmdRecStart() { return QStringLiteral("REC"); }    // 客户端→服务端：开始录音
inline QString cmdRecStop()  { return QStringLiteral("RECSTOP"); }// 客户端→服务端：停止录音
inline QString cmdChat()     { return QStringLiteral("CHAT"); }   // 客户端→服务端：对话状态/文本回传

// ---- 音频事件名（P3 语音链路，两端共用）----
// 上行（板端→PC）：{"ev":"audio","data":"<base64 PCM>"} / {"ev":"audio-end"}
// 下行（PC→板端）：TTS?rate=<n>&data=<base64 PCM>  命令
inline QString evAudio()    { return QStringLiteral("audio"); }
inline QString evAudioEnd() { return QStringLiteral("audio-end"); }

// 音频帧封装/解包。PCM 是二进制，行式 JSON 必须 base64 转文本。
// 块大小 640 字节 = 20ms@16k mono s16，一次按键约 1~5s，50~250 块。
inline QJsonObject audioToJson(const QByteArray& pcm)
{
    QJsonObject o;
    o.insert(QStringLiteral("ev"), evAudio());
    o.insert(QStringLiteral("data"), QString::fromLatin1(pcm.toBase64()));
    return o;
}
inline QByteArray audioFromJson(const QJsonObject& o)
{
    return QByteArray::fromBase64(o.value(QStringLiteral("data")).toString().toLatin1());
}

// ---- 引脚名（CTRL 命令用，两端同一套名字）----
inline QString pinName(int gpio)
{
    switch (gpio) {
    case SensorBus::PinBuzzer: return QStringLiteral("buzzer");
    case SensorBus::PinLed:    return QStringLiteral("led");
    case SensorBus::PinFan:    return QStringLiteral("fan");
    case SensorBus::PinRelay1: return QStringLiteral("relay1");
    case SensorBus::PinRelay2: return QStringLiteral("relay2");
    default:                   return QString();
    }
}

// 名字 → gpio，认不出返回 -1
inline int pinFromName(const QString& name)
{
    if (name == QLatin1String("buzzer")) return SensorBus::PinBuzzer;
    if (name == QLatin1String("led"))    return SensorBus::PinLed;
    if (name == QLatin1String("fan"))    return SensorBus::PinFan;
    if (name == QLatin1String("relay1")) return SensorBus::PinRelay1;
    if (name == QLatin1String("relay2")) return SensorBus::PinRelay2;
    return -1;
}

// ------------------------------------------------------------
//  SensorSample ↔ JSON
//  写成 inline 是为了让两端共用同一份实现——如果各写一份，
//  迟早出现"板端发 smoke、PC 端读 smokeV"这种改一处漏一处的问题。
// ------------------------------------------------------------
inline QJsonObject sampleToJson(const SensorSample& s)
{
    QJsonObject o;
    o.insert(QStringLiteral("t"),      QJsonValue(double(s.timestamp)));
    o.insert(QStringLiteral("dht"),    QJsonValue(s.validDht ? 1 : 0));
    o.insert(QStringLiteral("temp"),   QJsonValue(s.tempC));
    o.insert(QStringLiteral("hum"),    QJsonValue(s.humidity));
    o.insert(QStringLiteral("ads"),    QJsonValue(s.validAds ? 1 : 0));
    o.insert(QStringLiteral("smoke"),  QJsonValue(s.smokeV));
    o.insert(QStringLiteral("flame"),  QJsonValue(s.flameV));
    o.insert(QStringLiteral("rain"),   QJsonValue(s.rainV));
    o.insert(QStringLiteral("light"),  QJsonValue(s.lightV));
    o.insert(QStringLiteral("dist"),   QJsonValue(s.distanceCm));
    o.insert(QStringLiteral("distOk"), QJsonValue(s.validDist ? 1 : 0));
    o.insert(QStringLiteral("pir"),    QJsonValue(s.pir));
    return o;
}

inline SensorSample sampleFromJson(const QJsonObject& o)
{
    SensorSample s;
    s.timestamp  = qint64(o.value(QStringLiteral("t")).toDouble());
    s.validDht   = o.value(QStringLiteral("dht")).toInt() != 0;
    s.tempC      = o.value(QStringLiteral("temp")).toInt();
    s.humidity   = o.value(QStringLiteral("hum")).toInt();
    s.validAds   = o.value(QStringLiteral("ads")).toInt() != 0;
    s.smokeV     = o.value(QStringLiteral("smoke")).toDouble();
    s.flameV     = o.value(QStringLiteral("flame")).toDouble();
    s.rainV      = o.value(QStringLiteral("rain")).toDouble();
    s.lightV     = o.value(QStringLiteral("light")).toDouble();
    s.distanceCm = o.value(QStringLiteral("dist")).toDouble();
    s.validDist  = o.value(QStringLiteral("distOk")).toInt() != 0;
    s.pir        = o.value(QStringLiteral("pir")).toInt();
    return s;
}

} // namespace Sync

#endif // SYNCPROTOCOL_H
