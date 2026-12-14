#include "net/remoteclient.h"
#include "core/syncprotocol.h"
#include "core/logutil.h"
#include "core/settingutil.h"
#include "core/netconfig.h"
#include "core/datasource.h"       // 应用板端下发的配置变更
#include "model/alarmmodel.h"
#include "model/recordmodel.h"
#include "model/usermodel.h"

#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonArray>

RemoteClient* RemoteClient::m_instance = nullptr;

RemoteClient* RemoteClient::instance()
{
    if (!m_instance)
        m_instance = new RemoteClient();
    return m_instance;
}

void RemoteClient::destroy()
{
    if (m_instance) {
        m_instance->stop();
        delete m_instance;
        m_instance = nullptr;
    }
}

RemoteClient::RemoteClient()
{
    setObjectName(QStringLiteral("RemoteClient"));
    qRegisterMetaType<SensorSample>("SensorSample");
}

// ------------------------------------------------------------
//  连接
// ------------------------------------------------------------
void RemoteClient::start(const QString& host, quint16 port)
{
    if (host.trimmed().isEmpty()) {
        m_lastError = QStringLiteral("未配置板端地址");
        return;
    }

    const quint16 p = port ? port : Sync::DefaultPort;
    if (m_host == host && m_port == p && m_sock && m_sock->state() != QAbstractSocket::UnconnectedState)
        return;         // 已经在连/连上了

    stop();
    m_host = host.trimmed();
    m_port = p;
    m_hasSample = false;

    // 游标从本地库最大 id 起算：本地已经同步过的不用再拉
    m_alarmSince  = AlarmModel().maxId();
    m_recordSince = RecordModel().maxId();
    m_initialSyncDone = false;

    m_sock = new QTcpSocket(this);
    connect(m_sock, &QTcpSocket::connected,    this, &RemoteClient::onConnected);
    connect(m_sock, &QTcpSocket::disconnected, this, &RemoteClient::onDisconnected);
    connect(m_sock, &QTcpSocket::readyRead,    this, &RemoteClient::onReadyRead);
    connect(m_sock, static_cast<void (QTcpSocket::*)(QAbstractSocket::SocketError)>
                     (&QTcpSocket::error),     this, &RemoteClient::onSocketError);

    if (!m_reconnect) {
        m_reconnect = new QTimer(this);
        m_reconnect->setSingleShot(true);
        connect(m_reconnect, &QTimer::timeout, this, &RemoteClient::onReconnectTimeout);
    }

    // ★ 连上之后每 30 秒补一次增量（2026-12-08 加）
    //   以前只有"连接那一刻"同步一次：板端现场录完一段新片，PC 端不重连
    //   就永远看不到，用户以为两端不同步。30 秒是拿流量换来的响应速度
    //   （一次请求约 60 字节，回包也就几百字节）。
    if (!m_poll) {
        m_poll = new QTimer(this);
        m_poll->setInterval(30 * 1000);
        connect(m_poll, &QTimer::timeout, this, &RemoteClient::onPollTimeout);
    }

    LogUtil::info("同步", QStringLiteral("连接板端 %1:%2 …").arg(m_host).arg(m_port));
    m_sock->connectToHost(m_host, m_port);
}

void RemoteClient::stop()
{
    if (m_reconnect) m_reconnect->stop();
    if (m_poll)      m_poll->stop();
    if (m_sock) {
        // 先断信号再 abort：否则 abort 会触发 disconnected，
        // 把"主动停止"也当成掉线又去重连
        m_sock->disconnect(this);
        m_sock->abort();
        m_sock->deleteLater();
        m_sock = nullptr;
    }
    m_buf.clear();
}

bool RemoteClient::isConnected() const
{
    return m_sock && m_sock->state() == QAbstractSocket::ConnectedState;
}

QString RemoteClient::stateText() const
{
    if (m_host.isEmpty())  return QStringLiteral("未配置");
    if (isConnected())     return QStringLiteral("已连接 %1:%2").arg(m_host).arg(m_port);
    if (!m_lastError.isEmpty()) return QStringLiteral("未连接：%1").arg(m_lastError);
    return QStringLiteral("重连中 %1:%2").arg(m_host).arg(m_port);
}

void RemoteClient::onConnected()
{
    m_lastError.clear();
    m_everConnected = true;
    m_retryCount    = 0;
    LogUtil::info("同步", QStringLiteral("已连接板端 %1:%2").arg(m_host).arg(m_port));
    emit connectedChanged(true);
    requestInitialSync();
    if (m_poll && !m_poll->isActive())
        m_poll->start();
}

void RemoteClient::onPollTimeout()
{
    if (!isConnected())
        return;
    // 只拉增量：游标是本地库最大 id，板端只回比它大的行
    sendLine(QStringLiteral("%1?since=%2&limit=200").arg(Sync::cmdAlarms()).arg(m_alarmSince));
    sendLine(QStringLiteral("%1?since=%2&limit=200").arg(Sync::cmdRecords()).arg(m_recordSince));
}

void RemoteClient::onDisconnected()
{
    LogUtil::info("同步", QStringLiteral("与板端断开，%1 秒后重连").arg(Sync::ReconnectMs / 1000));
    m_buf.clear();
    if (m_poll) m_poll->stop();
    emit connectedChanged(false);
    if (m_reconnect) m_reconnect->start(Sync::ReconnectMs);
}

void RemoteClient::onSocketError()
{
    if (!m_sock) return;
    m_lastError = m_sock->errorString();
    LogUtil::warn("同步", QStringLiteral("板端连接失败：%1").arg(m_lastError));
    emit connectedChanged(false);
    // connectToHost 失败不会发 disconnected，得自己排重连
    if (m_reconnect && !m_reconnect->isActive())
        m_reconnect->start(Sync::ReconnectMs);
}

void RemoteClient::onReconnectTimeout()
{
    if (m_host.isEmpty() || isConnected())
        return;

    // ---- 局域网自愈：IP 变了也能自己找回来 ----
    // 只在"从来没连上过"的情况下做（例如答辩现场换了路由器、板子被
    // DHCP 重新分配了地址）。连上过又断通常是板子重启，直接重连旧地址
    // 更快，没必要每 9 秒阻塞 1 秒去广播。
    ++m_retryCount;
    if (!m_everConnected && NetConfig::autoDiscover() && (m_retryCount % 3) == 0) {
        NetConfig::Endpoint ep;
        if (NetConfig::discover(&ep, 900) &&
            (ep.host != m_host || ep.port != m_port)) {
            LogUtil::info("同步", QStringLiteral("广播发现板端新地址 %1:%2（原 %3:%4），切换")
                          .arg(ep.host).arg(ep.port).arg(m_host).arg(m_port));
            NetConfig::save(ep.host, ep.port);   // 写回配置，下次启动直接用新的
            m_host = ep.host;
            m_port = ep.port;
        }
    }

    if (m_sock) {
        m_sock->disconnect(this);
        m_sock->abort();
        m_sock->deleteLater();
        m_sock = nullptr;
    }
    start(m_host, m_port);
}

// ------------------------------------------------------------
//  收发
// ------------------------------------------------------------
void RemoteClient::sendLine(const QString& line)
{
    if (!isConnected()) return;
    QByteArray ba = line.toUtf8();
    ba.append('\n');
    m_sock->write(ba);
}

void RemoteClient::onReadyRead()
{
    if (!m_sock) return;
    m_buf += m_sock->readAll();
    if (m_buf.size() > 1024 * 1024) {   // 单条消息不该超过 1MB，防内存被撑爆
        LogUtil::warn("同步", QStringLiteral("板端返回过长，丢弃缓冲"));
        m_buf.clear();
        return;
    }

    int nl;
    while ((nl = m_buf.indexOf('\n')) >= 0) {
        const QByteArray raw = m_buf.left(nl).trimmed();
        m_buf.remove(0, nl + 1);
        if (raw.isEmpty()) continue;
        handleMessage(QString::fromUtf8(raw));
    }
}

void RemoteClient::handleMessage(const QString& line)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        LogUtil::warn("同步", QStringLiteral("板端返回无法解析：%1").arg(err.errorString()));
        return;
    }
    const QJsonObject o = doc.object();
    const QString ev = o.value(QStringLiteral("ev")).toString();

    // 板端注册用户后广播过来 → 写本地库，PC 端也能登录同一账号
    if (ev == QLatin1String("user")) {
        UserModel model;
        model.addMd5(o.value(QStringLiteral("account")).toString(),
                     o.value(QStringLiteral("md5")).toString(),
                     o.value(QStringLiteral("name")).toString(), 2);
        return;
    }

    if (ev == QLatin1String("snap")) {
        m_lastSample = Sync::sampleFromJson(o);
        m_hasSample  = o.value(QStringLiteral("dht")).toInt() != 0
                       || o.value(QStringLiteral("ads")).toInt() != 0
                       || o.value(QStringLiteral("distOk")).toInt() != 0
                       || o.contains(QStringLiteral("pir"));
        emit sampleReady(m_lastSample);
        return;
    }

    if (ev == QLatin1String("alarms")) {
        importAlarms(o.value(QStringLiteral("rows")).toArray());
        // 板端回带 maxId：一次拉满 200 条时客户端据此知道还没拉完
        const int maxId = o.value(QStringLiteral("maxId")).toInt();
        const int cnt   = o.value(QStringLiteral("rows")).toArray().size();
        if (cnt >= 200 && maxId > m_alarmSince) {
            sendLine(QStringLiteral("%1?since=%2&limit=200")
                     .arg(Sync::cmdAlarms()).arg(m_alarmSince));
        }
        return;
    }

    if (ev == QLatin1String("records")) {
        importRecords(o.value(QStringLiteral("rows")).toArray());

        // ★ 全量对账：增量同步只增不减，板端删掉的记录客户端靠 maxId 永远发现不了
        //   （现象：板端 1 条、PC 还留着 3 条，且文件已被板端删掉 → 全显示"文件缺失"）。
        //   板端每次响应都带 idsAll，本地不在其中的镜像行删掉（只删行，不动文件）。
        if (o.contains(QStringLiteral("idsAll"))) {
            QList<int> keep;
            const QJsonArray ids = o.value(QStringLiteral("idsAll")).toArray();
            keep.reserve(ids.size());
            for (const QJsonValue& v : ids)
                keep.append(v.toInt());

            RecordModel model;
            const int removed = model.removeNotIn(keep);
            if (removed > 0) {
                LogUtil::info("同步", QStringLiteral("录像对账：板端已删 %1 条，本地镜像同步删除")
                                        .arg(removed));
                emit recordsSynced(0);
            }
        }

        const int maxId = o.value(QStringLiteral("maxId")).toInt();
        const int cnt   = o.value(QStringLiteral("rows")).toArray().size();
        if (cnt >= 200 && maxId > m_recordSince) {
            sendLine(QStringLiteral("%1?since=%2&limit=200")
                     .arg(Sync::cmdRecords()).arg(m_recordSince));
        }
        return;
    }

    // 板端删了录像（触摸屏删除 / 另一台 PC 删除）→ 本地镜像行跟着删，保持两页一致
    if (ev == QLatin1String("record_del")) {
        QList<int> ids;
        for (const QJsonValue& v : o.value(QStringLiteral("ids")).toArray())
            ids.append(v.toInt());

        RecordModel model;
        int removed = 0;
        for (int id : ids)
            if (model.remove(id)) ++removed;

        if (removed > 0) {
            LogUtil::info("同步", QStringLiteral("板端删除录像 %1 条，本地镜像已同步").arg(removed));
            emit recordsSynced(0);
        }
        return;
    }

    if (ev == QLatin1String("settings")) {
        mergeSettings(o.value(QStringLiteral("kv")).toObject());
        return;
    }

    // 板端配置变了（触摸屏 / 小程序 / 另一台 PC 的 SET）→ 只应用，不再回推
    if (ev == QLatin1String("setting")) {
        DataSource::instance()->applyRemoteSetting(
            o.value(QStringLiteral("key")).toString(),
            o.value(QStringLiteral("val")).toString());
        return;
    }

    if (ev == QLatin1String("ctrl") || ev == QLatin1String("servo")
        || ev == QLatin1String("set")  || ev == QLatin1String("del")) {
        if (o.value(QStringLiteral("ok")).toInt() == 0) {
            LogUtil::warn("同步", QStringLiteral("板端拒绝：%1")
                          .arg(o.value(QStringLiteral("err")).toString()));
        }
        return;
    }

    if (ev == QLatin1String("audio")) {
        emit audioChunk(Sync::audioFromJson(o));
        return;
    }

    if (ev == QLatin1String("audio-end")) {
        emit audioEnd();
        return;
    }

    if (ev == QLatin1String("pong"))
        return;
}

void RemoteClient::requestInitialSync()
{
    // 顺序有讲究：先配置、再报警/录像。
    // 配置先到，后面的报警详情才能按板端阈值着色（阈值本身也是配置）。

    // 板端 RTC 是 1970（无电池）+ 访问不到外网 NTP，开机时钟必错；
    // 每次连上都校一次，否则录像文件名与记录时间全是错的（偏 5h24m 那种）。
    sendLine(QStringLiteral("%1?epoch=%2")
             .arg(Sync::cmdTime())
             .arg(QDateTime::currentSecsSinceEpoch()));

    sendLine(Sync::cmdSettings());
    sendLine(QStringLiteral("%1?since=%2&limit=200").arg(Sync::cmdAlarms()).arg(m_alarmSince));
    sendLine(QStringLiteral("%1?since=%2&limit=200").arg(Sync::cmdRecords()).arg(m_recordSince));
    sendLine(Sync::cmdSnap());   // 立即要一帧，别等 1s 后的推送
    m_initialSyncDone = true;
}

// ------------------------------------------------------------
//  写库
// ------------------------------------------------------------
void RemoteClient::importAlarms(const QJsonArray& rows)
{
    if (rows.isEmpty()) return;

    AlarmModel model;
    int imported = 0;
    for (const QJsonValue& v : rows) {
        const QJsonObject r = v.toObject();
        AlarmRow a;
        a.id         = r.value(QStringLiteral("id")).toInt();
        a.type       = r.value(QStringLiteral("type")).toString();
        a.deviceId   = r.value(QStringLiteral("deviceId")).toInt();
        a.channelId  = r.value(QStringLiteral("channelId")).toInt();
        a.detail     = r.value(QStringLiteral("detail")).toString();
        a.status     = r.value(QStringLiteral("status")).toInt();
        a.handleBy   = r.value(QStringLiteral("handleBy")).toString();
        a.handleTime = r.value(QStringLiteral("handleTime")).toString();
        a.createTime = r.value(QStringLiteral("createTime")).toString();

        if (a.id <= 0) continue;
        if (model.importRow(a)) {
            ++imported;
            if (a.id > m_alarmSince) m_alarmSince = a.id;
        }
    }

    if (imported > 0) {
        LogUtil::info("同步", QStringLiteral("同步报警 %1 条（游标到 #%2）")
                                .arg(imported).arg(m_alarmSince));
        emit alarmsSynced(imported);
    }
}

void RemoteClient::importRecords(const QJsonArray& rows)
{
    if (rows.isEmpty()) return;

    RecordModel model;
    int imported = 0;
    for (const QJsonValue& v : rows) {
        const QJsonObject r = v.toObject();
        RecordRow rec;
        rec.id        = r.value(QStringLiteral("id")).toInt();
        rec.channelNo = r.value(QStringLiteral("channelNo")).toInt();
        rec.path      = r.value(QStringLiteral("path")).toString();
        rec.startTime = r.value(QStringLiteral("startTime")).toString();
        rec.endTime   = r.value(QStringLiteral("endTime")).toString();
        rec.size      = r.value(QStringLiteral("size")).toInt();

        if (rec.id <= 0) continue;
        if (model.importRow(rec)) {
            ++imported;
            if (rec.id > m_recordSince) m_recordSince = rec.id;
        }
    }

    if (imported > 0) {
        LogUtil::info("同步", QStringLiteral("同步录像记录 %1 条").arg(imported));
        emit recordsSynced(imported);
    }
}

void RemoteClient::mergeSettings(const QJsonObject& kv)
{
    // 只覆盖板端确实有的键，本地独有的（比如 PC 自己的同步配置）保持不动
    int n = 0;
    for (auto it = kv.constBegin(); it != kv.constEnd(); ++it) {
        const QString key = it.key();
        if (key.startsWith(QLatin1String("sync.")))
            continue;       // sync.* 是本机配置，不能被板端覆盖，否则会自己改自己
        SettingUtil::set(key, it.value().toString());
        ++n;
    }
    if (n > 0) {
        LogUtil::info("同步", QStringLiteral("合并板端配置 %1 项").arg(n));
        emit settingsSynced();
    }
}

// ------------------------------------------------------------
//  远程动作
// ------------------------------------------------------------
void RemoteClient::setPin(int gpio, bool on)
{
    const QString name = Sync::pinName(gpio);
    if (name.isEmpty()) {
        LogUtil::warn("同步", QStringLiteral("引脚 %1 不支持远程控制").arg(gpio));
        return;
    }
    sendLine(QStringLiteral("%1?pin=%2&val=%3")
             .arg(Sync::cmdCtrl()).arg(name).arg(on ? 1 : 0));
}

void RemoteClient::servo()
{
    sendLine(Sync::cmdServo());
}

void RemoteClient::setSetting(const QString& key, const QString& val)
{
    sendLine(QStringLiteral("%1?key=%2&val=%3").arg(Sync::cmdSet()).arg(key).arg(val));
}

void RemoteClient::sendTts(const QByteArray& pcm, int sampleRate)
{
    if (pcm.isEmpty())
        return;
    // PCM 是二进制，进 URL 前 base64（line 里 ?data=<b64>）
    sendLine(QStringLiteral("%1?rate=%2&data=%3")
             .arg(Sync::cmdTts()).arg(sampleRate)
             .arg(QString::fromLatin1(pcm.toBase64())));
}

// 注册用户同步给板端（口令传 md5，不传明文）。板端写库后还会广播给其他 PC。
void RemoteClient::sendUser(const QString& account, const QString& md5, const QString& name)
{
    if (account.trimmed().isEmpty() || md5.isEmpty())
        return;
    sendLine(QStringLiteral("%1?account=%2&md5=%3&name=%4")
             .arg(Sync::cmdUser())
             .arg(QString::fromLatin1(QUrl::toPercentEncoding(account)))
             .arg(md5)
             .arg(QString::fromLatin1(QUrl::toPercentEncoding(name))));
}

void RemoteClient::startRecord()
{
    sendLine(Sync::cmdRecStart());
}

void RemoteClient::stopRecord()
{
    sendLine(Sync::cmdRecStop());
}

void RemoteClient::sendChat(const QString& type, const QString& text)
{
    // text 是 UTF-8，可能含中文/换行，必须 URL 编码，否则行协议会被截断
    sendLine(QStringLiteral("%1?type=%2&text=%3")
             .arg(Sync::cmdChat())
             .arg(QString::fromLatin1(QUrl::toPercentEncoding(type)))
             .arg(QString::fromLatin1(QUrl::toPercentEncoding(text))));
}

void RemoteClient::deleteAlarm(int id)
{
    sendLine(QStringLiteral("%1?table=alarm&id=%2").arg(Sync::cmdDel()).arg(id));
}

void RemoteClient::deleteAlarmRange(const QString& begin, const QString& end)
{
    sendLine(QStringLiteral("%1?table=alarm&begin=%2&end=%3")
             .arg(Sync::cmdDelRange()).arg(begin).arg(end));
}

void RemoteClient::deleteRecord(int id)
{
    sendLine(QStringLiteral("%1?table=record&id=%2").arg(Sync::cmdDel()).arg(id));
}

void RemoteClient::deleteRecordRange(const QString& begin, const QString& end)
{
    sendLine(QStringLiteral("%1?table=record&begin=%2&end=%3")
             .arg(Sync::cmdDelRange()).arg(begin).arg(end));
}
