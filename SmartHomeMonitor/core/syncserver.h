#ifndef SYNCSERVER_H
#define SYNCSERVER_H

// ============================================================
//  SyncServer —— 板端数据服务（TCP Server，默认 9500 端口）
//
//  为什么板端开服务、PC 端做客户端（而不是反过来）：
//    板子是有传感器的那个"设备"，PC 是"上位机"。设备等上位机来连，
//    是监控类系统的常规关系；反过来 PC 得先知道板子在哪，一样要多配一项。
//    而且板端监听后，`telnet 192.168.14.99 9500` 就能手敲 PING 验活，
//    现场排查不用装任何工具（板子上连 sqlite3 CLI 都没有）。
//
//  线程模型：
//    QTcpServer / QTcpSocket 全部在 GUI 线程（事件驱动、非阻塞）。
//    采集线程每 200ms emit 一次 sampleReady，这里**不转发**，只存最新值，
//    由 1s 定时器统一广播 —— 否则 200ms 一帧纯属浪费（DHT11 本身 2s 才更新）。
//
//  和 sensorhub 的分工：
//    SensorHub 负责"读硬件"，SyncServer 负责"对外说数据"。
//    两者不直接依赖，由 main.cpp 把 sampleReady 接过来，这样
//    SyncServer 能单独关掉（比如做本地演示）而不影响采集。
// ============================================================

#include <QObject>
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

#include "core/sensorbus.h"

class QTcpServer;
class QTcpSocket;
class QTimer;
class QUdpSocket;
struct AlarmRow;

class SyncServer : public QObject
{
    Q_OBJECT
public:
    static SyncServer* instance();
    static void destroy();

    // 开始监听。port=0 用 Sync::DefaultPort。已在监听则直接返回 true。
    bool start(quint16 port = 0);
    void stop();

    bool isListening() const;
    quint16 port() const;
    int clientCount() const;
    QString lastError() const { return m_lastError; }

public slots:
    // 采集线程 → 这里（跨线程 queued）。只记最新值，不立刻发。
    void onSample(const SensorSample& s);
    // 报警新增时立即单播给所有客户端（不用等下一次增量轮询）
    void onNewAlarm(const AlarmRow& a);

public:
    // ---- P3 音频：板端录音 → 推给所有客户端；客户端 TTS → 板端放音 ----
    void sendAudio(const QByteArray& pcm);    // 一块 PCM（已 base64），广播
    void sendAudioEnd();                      // 一段录音结束，通知客户端分段

    // 注册新用户后广播给所有已连 PC（两端账号同步；口令传 md5，不传明文）
    void broadcastUser(const QString& account, const QString& md5, const QString& name);

    // 板端删了录像记录 → 广播给已连 PC，让对端镜像行跟着删（否则两端口径不一致：
    // 板端 1 条、PC 还留着 3 条，且那 3 个文件已被板端删掉，PC 上全部显示"文件缺失"）
    void broadcastRecordDeleted(const QList<int>& ids);

    // 配置变更（布防 / 阈值 / 其他 setting）→ 广播给已连 PC。
    // 板端触摸屏、小程序 cmd、PC 的 SET 三种来源最终都会走到这里。
    void broadcastSetting(const QString& key, const QString& value);

signals:
    // PC 端把对话状态/文本回传（CHAT 命令），板端界面据此刷新
    void chatReceived(const QString& type, const QString& text);

private slots:
    void onNewConnection();
    void onReadyRead();
    void onDisconnected();
    void onBroadcastTick();
    // 局域网广播发现：收到 "SMARTHOME_DISCOVER/1" 就单播回自己的地址+端口
    void onDiscoveryDatagram();

private:
    SyncServer();
    SyncServer(const SyncServer&) = delete;

    // ★ 客户端接入时记下 PC 的 IP，并在 NAS 没挂上时补挂一次（DESIGN §3.6）
    //   为什么放在这里：板子要挂的是"PC 的共享目录"，PC 的地址只有连接建立时才知道。
    void tryMountPcShare(const QString& peerIp);
    SyncServer& operator=(const SyncServer&) = delete;

    void handleCommand(QTcpSocket* sock, const QString& line);
    void sendJson(QTcpSocket* sock, const QJsonObject& obj);
    void broadcast(const QJsonObject& obj);

    // 单条命令的实现（分开写，handleCommand 只做分发）
    void cmdAlarms(QTcpSocket* sock, const QHash<QString, QString>& q);
    void cmdRecords(QTcpSocket* sock, const QHash<QString, QString>& q);
    void cmdTimeSync(QTcpSocket* sock, const QHash<QString, QString>& q);
    void cmdSettings(QTcpSocket* sock);
    void cmdCtrl(QTcpSocket* sock, const QHash<QString, QString>& q);
    void cmdSet(QTcpSocket* sock, const QHash<QString, QString>& q);
    void cmdDelete(QTcpSocket* sock, const QHash<QString, QString>& q, bool isRange);
    void cmdTts(QTcpSocket* sock, const QHash<QString, QString>& q);

    static QHash<QString, QString> parseQuery(const QString& line);
    static QString commandOf(const QString& line);

    static SyncServer* m_instance;

    QTcpServer* m_server = nullptr;
    QTimer*     m_tick   = nullptr;
    QUdpSocket* m_udp    = nullptr;     // 广播发现用的 UDP 监听（板端）
    QList<QTcpSocket*>  m_clients;
    QHash<QTcpSocket*, QByteArray> m_buf;   // 每个连接的半包缓冲
    SensorSample m_lastSample;
    bool    m_hasSample = false;
    quint16 m_port = 0;
    QString m_lastError;
};

#endif // SYNCSERVER_H
