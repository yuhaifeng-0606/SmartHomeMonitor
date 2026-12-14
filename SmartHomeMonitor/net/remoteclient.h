#ifndef REMOTECLIENT_H
#define REMOTECLIENT_H

// ============================================================
//  RemoteClient —— PC 端远程数据客户端（板端 SyncServer 的对手方）
//
//  为什么 PC 端需要它：
//     PC 上没有 GPIO、没有 DHT11，SensorBus 初始化必失败，界面就只能
//     显示"-- / 离线 / 共 0 条"。数据其实全在板子上（板端一直在采集、
//     判报警、落库），PC 缺的只是一条把数据拿过来的路。
//
//  工作方式：
//     连上板端 → 先补差量（报警/录像/配置）+ 拉一帧快照
//     之后被动收板端 1s 一帧的 snap 推送，不再主动轮询
//     断线 → 3s 后自动重连（板子重启、网线插拔都能自己恢复）
//
//  写库方向：
//     报警/录像增量会写到 PC 本地库（保留板端 id），这样报警页、回放页、
//     主控页的现有刷新逻辑一行都不用改 —— 它们本来就是读本地库的。
//     这是整套方案最省事的地方：把"远程"伪装成"本地有数据"。
// ============================================================

#include <QObject>
#include <QByteArray>
#include <QString>
#include <QJsonObject>
#include <QJsonArray>

#include "core/sensorbus.h"

class QTcpSocket;
class QTimer;

class RemoteClient : public QObject
{
    Q_OBJECT
public:
    static RemoteClient* instance();
    static void destroy();

    // 连板子。已在连同一个地址则不重复操作；地址变了会先断开再连。
    void start(const QString& host, quint16 port);
    void stop();

    bool isConnected() const;
    QString host() const { return m_host; }
    quint16 port() const { return m_port; }
    QString stateText() const;          // 给设置页显示的一句话
    SensorSample lastSample() const { return m_lastSample; }
    bool hasSample() const { return m_hasSample; }

    // ---- 远程动作（远程模式下 EnvView / 设置页走这里）----
    void setPin(int gpio, bool on);
    void servo();
    void setSetting(const QString& key, const QString& val);
    void deleteAlarm(int id);
    void deleteAlarmRange(const QString& begin, const QString& end);
    void deleteRecord(int id);
    void deleteRecordRange(const QString& begin, const QString& end);

    // ---- P3 音频：PC 端把 TTS 音频发回板端播放 ----
    void sendTts(const QByteArray& pcm, int sampleRate);
    void sendUser(const QString& account, const QString& md5, const QString& name);  // 注册用户同步

    void startRecord();                    // 让板端开始录音（麦克风在板端）
    void stopRecord();
    void sendChat(const QString& type, const QString& text);  // 对话状态/文本回传板端

signals:
    void connectedChanged(bool connected);
    void sampleReady(const SensorSample& s);
    void alarmsSynced(int imported);      // 本次写进本地库的报警条数
    void recordsSynced(int imported);
    void settingsSynced();                // 板端配置已合并进本地 t_setting
    void audioChunk(const QByteArray& pcm);  // 板端录音推过来的一块 PCM
    void audioEnd();                          // 一段录音结束

private slots:
    void onConnected();
    void onDisconnected();
    void onReadyRead();
    void onSocketError();
    void onReconnectTimeout();
    void onPollTimeout();                 // 定时拉增量（板端新录的片不必重连才看得到）

private:
    RemoteClient();
    RemoteClient(const RemoteClient&) = delete;
    RemoteClient& operator=(const RemoteClient&) = delete;

    void sendLine(const QString& line);   // 未连接时静默丢弃
    void handleMessage(const QString& line);

    void requestInitialSync();            // 连上后补差量
    void importAlarms(const QJsonArray& rows);
    void importRecords(const QJsonArray& rows);
    void mergeSettings(const QJsonObject& kv);

    static RemoteClient* m_instance;

    QTcpSocket* m_sock = nullptr;
    QTimer*     m_reconnect = nullptr;
    QTimer*     m_poll = nullptr;         // 30s 一次增量拉取（报警 + 录像）
    QString     m_host;
    quint16     m_port = 0;
    QByteArray  m_buf;
    SensorSample m_lastSample;
    bool        m_hasSample = false;
    QString     m_lastError;

    // 差量同步游标：初始取本地库最大 id，板端新数据 id 一定比它大。
    // 不做"发 0 全量"是因为板子跑久了 t_alarm 上万行，每次连上都全量拉
    // 会把 528MHz 的板子拖住好几秒。
    int m_alarmSince  = 0;
    int m_recordSince = 0;
    bool m_initialSyncDone = false;

    // 局域网自愈用：
    //   m_everConnected  —— 一次都没连上过，才值得反复做广播发现
    //                       （连上过又断，多是板子重启，等它起来就行，
    //                         这时候每 9 秒阻塞 1 秒去广播纯属添乱）
    //   m_retryCount     —— 重连次数，用来控制"每 3 次发现一次"的节奏
    bool m_everConnected = false;
    int  m_retryCount = 0;
};

#endif // REMOTECLIENT_H
