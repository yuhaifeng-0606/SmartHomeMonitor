#ifndef MQTTBRIDGE_H
#define MQTTBRIDGE_H

// ============================================================
//  MqttBridge —— 板端 ↔ ESP-01S 串口桥接（P4 微信远程）
//
//  链路：小程序 --WSS--> EMQX Cloud <--MQTT TLS--> ESP-01S <--UART2--> 本类
//
//  上行（1s 一次）：SensorSample → {"t":25,"h":60,"smoke":0,"fire":0,
//                                   "rain":0,"dist":120,"arm":1,"alarm":0}
//                  写 /dev/ttymxc1 → ESP publish 到 smh/dev001/report
//  下行：读 /dev/ttymxc1 的 {"dev":"relay","val":1} → 调 DataSource 执行
//        dev 取值：relay/fan/buzzer/led/relay2（→ GPIO）、arm（→ 布防开关）
//
//  ★ ESP 会往同一串口打诊断行（#WIFI OK / #MQTT OK / #HB ...），一律以
//    '#' 开头，这里直接丢弃，不进 JSON 解析。
//  ★ 串口必须独占：旧 uartkeysrv.service 也抢 /dev/ttymxc1，已 stop+disable。
// ============================================================

#include <QObject>
#include <QByteArray>

#include "core/sensorbus.h"

class QSerialPort;
class QTimer;

class MqttBridge : public QObject
{
    Q_OBJECT
public:
    static MqttBridge* instance();
    static void destroy();

    void start(const QString& portName = QStringLiteral("/dev/ttymxc1"));
    void stop();
    bool isReady() const;

signals:
    void cmdReceived(const QString& dev, int val);   // 仅供日志/调试观察

private slots:
    void onReadyRead();
    void onReportTick();
    void onSample(const SensorSample& s);

private:
    MqttBridge();
    ~MqttBridge() override;
    MqttBridge(const MqttBridge&) = delete;
    MqttBridge& operator=(const MqttBridge&) = delete;

    void handleLine(const QString& line);
    void execCommand(const QString& dev, int val);
    void sendAlarmList();
    QString buildReport() const;

    static MqttBridge* m_instance;

    QSerialPort* m_ser  = nullptr;
    QTimer*      m_tick = nullptr;
    QByteArray   m_buf;
    SensorSample m_last;
    bool         m_hasSample = false;
};

#endif // MQTTBRIDGE_H
