#include "core/syncserver.h"
#include "core/syncprotocol.h"
#include "core/logutil.h"
#include "core/settingutil.h"
#include "core/datasource.h"       // 配置变更统一入口 + 布防/阈值镜像
#include "core/storagepath.h"      // 判断 NAS 是否已挂上（§3.6）
#include "core/audiolink.h"        // P3：TTS 命令 → 板端放音
#include "model/alarmmodel.h"
#include "model/recordmodel.h"
#include "model/usermodel.h"
#include "data/mysqlite.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QUrl>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDateTime>
#include <QProcess>

#ifndef Q_OS_WIN
#include <sys/time.h>              // settimeofday（PC 时间下发校时，仅板端）
#endif
#include <QDir>
#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>

SyncServer* SyncServer::m_instance = nullptr;

SyncServer* SyncServer::instance()
{
    if (!m_instance)
        m_instance = new SyncServer();
    return m_instance;
}

void SyncServer::destroy()
{
    if (m_instance) {
        m_instance->stop();
        delete m_instance;
        m_instance = nullptr;
    }
}

SyncServer::SyncServer()
{
    setObjectName(QStringLiteral("SyncServer"));
    qRegisterMetaType<SensorSample>("SensorSample");

    // 板端任何来源改了配置（触摸屏 / 小程序 cmd / PC 的 SET）都要广播给 PC。
    // 之前没有这条链路：板端改布防只有小程序能看到（靠 report 的 arm 字段），
    // PC 端设置页一直停在旧值 —— 用户报的"三端只同步两两之间的一部分"就是这里。
    connect(DataSource::instance(), &DataSource::settingChanged,
            this, &SyncServer::broadcastSetting);
}

bool SyncServer::start(quint16 port)
{
    if (m_server && m_server->isListening())
        return true;

    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, &SyncServer::onNewConnection);
    }
    if (!m_tick) {
        m_tick = new QTimer(this);
        connect(m_tick, &QTimer::timeout, this, &SyncServer::onBroadcastTick);
    }

    const quint16 p = port ? port : Sync::DefaultPort;
    // 监听全部网卡：板子 IP 可能被改（192.168.14.x 段里换过 .99/.100/.118），
    // 绑死某个地址的话换一次就要重编一次
    if (!m_server->listen(QHostAddress::Any, p)) {
        m_lastError = m_server->errorString();
        LogUtil::warn("同步", QStringLiteral("同步服务启动失败（端口 %1）：%2")
                      .arg(p).arg(m_lastError));
        return false;
    }

    m_port = m_server->serverPort();
    m_tick->start(Sync::PushIntervalMs);

    LogUtil::info("同步", QStringLiteral("同步服务已启动，监听 0.0.0.0:%1（协议 v%2）")
                  .arg(m_port).arg(Sync::ProtoVer));

    // ---- UDP 广播发现监听 ----
    // 起不来不影响 TCP 服务（只是"自动找板子"用不了，手填 IP 照样连），
    // 所以这里只 warn 不 return false。
    if (!m_udp) {
        m_udp = new QUdpSocket(this);
        connect(m_udp, &QUdpSocket::readyRead, this, &SyncServer::onDiscoveryDatagram);
    }
    // ShareAddress：同机多实例/重启时端口不会被 TIME_WAIT 占死
    if (!m_udp->bind(QHostAddress(QHostAddress::AnyIPv4), Sync::DiscoveryPort,
                     QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        LogUtil::warn("同步", QStringLiteral("广播发现端口 %1 绑定失败：%2（不影响手填 IP 连接）")
                      .arg(Sync::DiscoveryPort).arg(m_udp->errorString()));
    } else {
        LogUtil::info("同步", QStringLiteral("广播发现已开启，UDP 0.0.0.0:%1")
                      .arg(Sync::DiscoveryPort));
    }

    return true;
}

// ------------------------------------------------------------
//  局域网广播发现：PC 端广播 → 这里单播回自己的地址与端口
//
//  为什么回包要带 ip：板子上有 eth0/wlan0 两张网卡，PC 收到的源地址
//  可能是 192.168.14.99，也可能是 NAT 后的别的地址；这里显式告诉对方
//  "该连哪个"，比让它猜源地址可靠。算不出来就留空，PC 端会用源地址兜底。
// ------------------------------------------------------------
void SyncServer::onDiscoveryDatagram()
{
    while (m_udp && m_udp->hasPendingDatagrams()) {
        QByteArray buf;
        buf.resize(int(m_udp->pendingDatagramSize()));
        QHostAddress from;
        quint16 fromPort = 0;
        const qint64 n = m_udp->readDatagram(buf.data(), buf.size(), &from, &fromPort);
        if (n <= 0)
            continue;

        const QString req = QString::fromUtf8(buf.left(int(n))).trimmed();
        if (req != Sync::discoveryProbe())
            continue;   // 不是我们的协议，可能是别的软件的广播，忽略

        QJsonObject o;
        o.insert(QStringLiteral("ev"),    QStringLiteral("hello"));
        o.insert(QStringLiteral("proto"), Sync::ProtoVer);
        o.insert(QStringLiteral("port"),  int(m_port));
        o.insert(QStringLiteral("name"),  QStringLiteral("i.MX6ULL-SmartHome"));

        // 用"回包要走的那个网卡"的地址，而不是随便取第一个网卡：
        // 板子上 eth0 与 wlan0 可能不同网段，PC 从哪个口找过来就回哪个口。
        QString ip;
        const QList<QNetworkInterface> nis = QNetworkInterface::allInterfaces();
        for (const QNetworkInterface& ni : nis) {
            const QNetworkInterface::InterfaceFlags f = ni.flags();
            if (!(f & QNetworkInterface::IsUp) || (f & QNetworkInterface::IsLoopBack))
                continue;
            const QList<QNetworkAddressEntry> addrs = ni.addressEntries();
            for (const QNetworkAddressEntry& e : addrs) {
                if (e.ip().protocol() != QAbstractSocket::IPv4Protocol)
                    continue;
                if (e.ip().isLoopback())
                    continue;
                // 与请求方同网段的优先
                const quint32 mask = e.netmask().toIPv4Address();
                if ((from.toIPv4Address() & mask) == (e.ip().toIPv4Address() & mask)) {
                    ip = e.ip().toString();
                    break;
                }
                if (ip.isEmpty())
                    ip = e.ip().toString();
            }
            if (!ip.isEmpty())
                break;
        }
        if (!ip.isEmpty())
            o.insert(QStringLiteral("ip"), ip);

        const QByteArray payload = QJsonDocument(o).toJson(QJsonDocument::Compact);
        m_udp->writeDatagram(payload, from, fromPort);

        LogUtil::info("同步", QStringLiteral("收到广播发现请求（来自 %1），已回 %2:%3")
                      .arg(from.toString()).arg(ip).arg(m_port));
    }
}

void SyncServer::stop()
{
    if (m_tick) m_tick->stop();
    for (QTcpSocket* s : m_clients) {
        s->disconnectFromHost();
        s->deleteLater();
    }
    m_clients.clear();
    m_buf.clear();
    if (m_server && m_server->isListening()) {
        m_server->close();
        LogUtil::info("同步", QStringLiteral("同步服务已停止"));
    }
    if (m_udp) {
        m_udp->close();      // 只关端口不删对象：下次 start() 还要用
    }
}

bool SyncServer::isListening() const { return m_server && m_server->isListening(); }
quint16 SyncServer::port() const     { return m_port; }
int SyncServer::clientCount() const  { return m_clients.size(); }

// ------------------------------------------------------------
//  连接管理
// ------------------------------------------------------------
void SyncServer::tryMountPcShare(const QString& peerIpRaw)
{
#if defined(Q_OS_LINUX)
    // ★ IPv4 客户端连上来时 peerAddress() 可能是 IPv4-mapped 形式（::ffff:192.168.14.51），
    //   ping / mount 都不认这种写法（表现为脚本一直"PC 不通"）。这里统一还原成点分十进制。
    QString peerIp = peerIpRaw;
    if (peerIp.startsWith(QLatin1String("::ffff:"), Qt::CaseInsensitive))
        peerIp = peerIp.mid(7);
    if (peerIp.isEmpty() || peerIp == QLatin1String("127.0.0.1")
            || peerIp == QLatin1String("::1"))
        return;

    // ① 记下 PC 的地址：nas-mount.sh 优先读它（DHCP 换 IP 不用改任何配置）
    QDir().mkpath(QStringLiteral("/run/smarthome"));
    QFile pf(QStringLiteral("/run/smarthome/pc.ip"));
    if (pf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        pf.write(peerIp.toUtf8());
        pf.close();
    }

    // ② NAS 已经挂上就什么都不做（current() 有 10s 缓存，不会每连接都读 /proc/mounts）
    if (StoragePath::current().kind == QLatin1String("nas"))
        return;

    const QString script = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("net/nas-mount.sh"));
    if (!QFile::exists(script)) {
        LogUtil::warn("存储", QStringLiteral("找不到挂载脚本 %1，录像会落到本机").arg(script));
        return;
    }

    // ③ 异步执行（放主线程同步跑会把界面卡住 3~6 秒；脚本内部已有超时与重试）
    LogUtil::info("存储", QStringLiteral("NAS 未挂载，尝试挂 PC(%1) 的共享目录 …").arg(peerIp));
    QProcess* p = new QProcess(this);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PC_IP_HINT"), peerIp);
    p->setProcessEnvironment(env);
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, p](int code, QProcess::ExitStatus st) {
        StoragePath::invalidate();        // 让下次取目录时重新探测
        if (code == 0 && st == QProcess::NormalExit)
            LogUtil::info("存储", QStringLiteral("NAS 挂载成功：%1").arg(StoragePath::current().recordDir));
        else
            LogUtil::warn("存储", QStringLiteral("NAS 挂载失败(code=%1)，继续落本地").arg(code));
        p->deleteLater();
    });
    p->start(script, QStringList() << QStringLiteral("--quiet"));
#else
    Q_UNUSED(peerIpRaw);
#endif
}

void SyncServer::onNewConnection()
{
    while (m_server->hasPendingConnections()) {
        QTcpSocket* sock = m_server->nextPendingConnection();
        m_clients << sock;
        m_buf.insert(sock, QByteArray());

        connect(sock, &QTcpSocket::readyRead,    this, &SyncServer::onReadyRead);
        connect(sock, &QTcpSocket::disconnected, this, &SyncServer::onDisconnected);

        // 小包 + 低延迟：传感器数据一秒一帧，攒包会让界面看起来更"卡"
        sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);

        LogUtil::info("同步", QStringLiteral("客户端接入 %1:%2（当前 %3 个）")
                      .arg(sock->peerAddress().toString()).arg(sock->peerPort())
                      .arg(m_clients.size()));

        // ★ 客户端接入 = 知道 PC 现在是什么地址了（DESIGN §3.6）
        //   板子要挂载的是"PC 的共享目录"，所以 PC 的 IP 只有这里拿得到。
        //   写进 /run/smarthome/pc.ip 给 net/nas-mount.sh 读，DHCP 换了 IP 也不用改配置。
        //   顺带：如果 NAS 还没挂上（开机时 PC 没开、网线刚插），这次接入就补挂一次。
        tryMountPcShare(sock->peerAddress().toString());

        // 连上先回一帧快照，PC 端不用等下一个 tick 才有数据
        if (m_hasSample) {
            QJsonObject o = Sync::sampleToJson(m_lastSample);
            o.insert(QStringLiteral("ev"), QStringLiteral("snap"));
            o.insert(QStringLiteral("ok"), 1);
            sendJson(sock, o);
        }
    }
}

void SyncServer::onDisconnected()
{
    QTcpSocket* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) return;
    m_clients.removeAll(sock);
    m_buf.remove(sock);
    LogUtil::info("同步", QStringLiteral("客户端断开（剩余 %1 个）").arg(m_clients.size()));
    sock->deleteLater();
}

// ------------------------------------------------------------
//  收包：按 '\n' 拆行。TCP 是流，一次 readyRead 可能半条也可能三条，
//  所以每个连接都有自己的缓冲。
// ------------------------------------------------------------
void SyncServer::onReadyRead()
{
    QTcpSocket* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) return;

    QByteArray& buf = m_buf[sock];
    buf += sock->readAll();

    // 防滥用上限：普通命令行只有几十字节，但 **TTS 一行是
    //   "TTS?rate=16000&data=<base64>"，3 秒 16k 单声道就有 ~128KB**，
    //   原来卡 8192 会把这行反复清掉 → 板端永远收不到 TTS（无声）。
    //   放宽到 512KB（约 12 秒语音），仍能挡住真正的垃圾流。
    const int kMaxLine = 512 * 1024;
    if (buf.size() > kMaxLine) {
        LogUtil::warn("同步", QStringLiteral("客户端命令过长(%1)，丢弃缓冲").arg(buf.size()));
        buf.clear();
        return;
    }

    int nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
        const QByteArray raw = buf.left(nl).trimmed();
        buf.remove(0, nl + 1);
        if (raw.isEmpty()) continue;
        handleCommand(sock, QString::fromUtf8(raw));
    }
}

// ------------------------------------------------------------
//  命令分发
// ------------------------------------------------------------
QString SyncServer::commandOf(const QString& line)
{
    const int q = line.indexOf(QLatin1Char('?'));
    const QString head = (q < 0) ? line : line.left(q);
    return head.trimmed().toUpper();
}

QHash<QString, QString> SyncServer::parseQuery(const QString& line)
{
    QHash<QString, QString> out;
    const int q = line.indexOf(QLatin1Char('?'));
    if (q < 0) return out;

    const QStringList parts = line.mid(q + 1).split(QLatin1Char('&'), QString::SkipEmptyParts);
    for (const QString& p : parts) {
        const int eq = p.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        out.insert(p.left(eq).trimmed().toLower(), p.mid(eq + 1).trimmed());
    }
    return out;
}

void SyncServer::handleCommand(QTcpSocket* sock, const QString& line)
{
    const QString cmd = commandOf(line);

    if (cmd == Sync::cmdPing()) {
        QJsonObject o;
        o.insert(QStringLiteral("ok"), 1);
        o.insert(QStringLiteral("ev"), QStringLiteral("pong"));
        o.insert(QStringLiteral("app"), QStringLiteral("SmartHomeMonitor"));
        o.insert(QStringLiteral("ver"), Sync::ProtoVer);
        o.insert(QStringLiteral("ts"), QJsonValue(double(QDateTime::currentMSecsSinceEpoch())));
        sendJson(sock, o);
        return;
    }

    if (cmd == Sync::cmdSnap()) {
        QJsonObject o = Sync::sampleToJson(m_lastSample);
        o.insert(QStringLiteral("ev"), QStringLiteral("snap"));
        o.insert(QStringLiteral("ok"), m_hasSample ? 1 : 0);
        sendJson(sock, o);
        return;
    }

    if (cmd == Sync::cmdAlarms())  { cmdAlarms(sock, parseQuery(line));  return; }
    if (cmd == Sync::cmdRecords()) { cmdRecords(sock, parseQuery(line)); return; }
    if (cmd == Sync::cmdSettings()){ cmdSettings(sock);                  return; }
    if (cmd == Sync::cmdCtrl())    { cmdCtrl(sock, parseQuery(line));    return; }
    if (cmd == Sync::cmdSet())     { cmdSet(sock, parseQuery(line));     return; }
    if (cmd == Sync::cmdDel())     { cmdDelete(sock, parseQuery(line), false); return; }
    if (cmd == Sync::cmdDelRange()){ cmdDelete(sock, parseQuery(line), true);  return; }

    if (cmd == Sync::cmdServo()) {
        const int angle = SensorBus::instance()->servoToggle();
        QJsonObject o;
        o.insert(QStringLiteral("ok"), angle >= 0 ? 1 : 0);
        o.insert(QStringLiteral("ev"), QStringLiteral("servo"));
        o.insert(QStringLiteral("angle"), angle);
        if (angle < 0) o.insert(QStringLiteral("err"), QStringLiteral("舵机不可用"));
        sendJson(sock, o);
        return;
    }

    // 时间同步（PC → 板端）：板端 RTC 无电池、又访问不到外网 NTP，
    // 每次开机时钟都是错的（实测偏 5h24m，录像文件名/记录时间跟着全错）
    if (cmd == Sync::cmdTime()) { cmdTimeSync(sock, parseQuery(line)); return; }

    if (cmd == Sync::cmdBye()) {
        sock->disconnectFromHost();
        return;
    }

    if (cmd == Sync::cmdTts()) { cmdTts(sock, parseQuery(line)); return; }

    // 注册用户同步（PC 注册 → 写板端库 → 广播给其他 PC）
    if (cmd == Sync::cmdUser()) {        const QHash<QString, QString> q = parseQuery(line);
        const QString acc  = QUrl::fromPercentEncoding(q.value(QStringLiteral("account")).toLatin1()).trimmed();
        const QString md5  = q.value(QStringLiteral("md5"));
        const QString name = QUrl::fromPercentEncoding(q.value(QStringLiteral("name")).toLatin1()).trimmed();

        UserModel model;
        const int id = model.addMd5(acc, md5, name, 2);
        QJsonObject o;
        o.insert(QStringLiteral("ok"), id >= 0 ? 1 : 0);
        if (id < 0) o.insert(QStringLiteral("err"), model.lastError());
        sendJson(sock, o);

        if (id >= 0)
            broadcastUser(acc, md5, name);   // 其他已连 PC 也跟着建账号
        return;
    }

    if (cmd == Sync::cmdChat()) {
        const QHash<QString, QString> q = parseQuery(line);
        const QString type = q.value(QStringLiteral("type"));
        // text 由客户端做百分号编码（中文/换行安全），这里还原
        const QString text = QUrl::fromPercentEncoding(
            q.value(QStringLiteral("text")).toLatin1());
        emit chatReceived(type, text);
        QJsonObject o;
        o.insert(QStringLiteral("ok"), 1);
        o.insert(QStringLiteral("ev"), QStringLiteral("chat"));
        sendJson(sock, o);
        return;
    }

    if (cmd == Sync::cmdRecStart() || cmd == Sync::cmdRecStop()) {
        AudioLink* al = AudioLink::instance();
        if (!al->recordReady())
            al->probe();
        const bool start = (cmd == Sync::cmdRecStart());
        const bool ok = start ? al->startRecord() : (al->stopRecord(), true);
        QJsonObject o;
        o.insert(QStringLiteral("ok"), ok ? 1 : 0);
        o.insert(QStringLiteral("ev"), start ? QStringLiteral("rec") : QStringLiteral("rec-stop"));
        if (!ok)
            o.insert(QStringLiteral("err"), al->lastError());
        sendJson(sock, o);
        return;
    }

    QJsonObject o;
    o.insert(QStringLiteral("ok"), 0);
    o.insert(QStringLiteral("err"), QStringLiteral("unknown command: %1").arg(cmd));
    sendJson(sock, o);
}

void SyncServer::cmdAlarms(QTcpSocket* sock, const QHash<QString, QString>& q)
{
    const int since = q.value(QStringLiteral("since"), QStringLiteral("0")).toInt();
    const int limit = q.value(QStringLiteral("limit"), QStringLiteral("200")).toInt();

    AlarmModel model;
    const QList<AlarmRow> rows = model.querySince(since, limit);

    QJsonArray arr;
    for (const AlarmRow& a : rows) {
        QJsonObject r;
        r.insert(QStringLiteral("id"),        a.id);
        r.insert(QStringLiteral("type"),      a.type);
        r.insert(QStringLiteral("deviceId"),  a.deviceId);
        r.insert(QStringLiteral("channelId"), a.channelId);
        r.insert(QStringLiteral("detail"),    a.detail);
        r.insert(QStringLiteral("status"),    a.status);
        r.insert(QStringLiteral("handleBy"),  a.handleBy);
        r.insert(QStringLiteral("handleTime"),a.handleTime);
        r.insert(QStringLiteral("createTime"),a.createTime);
        arr.append(r);
    }

    QJsonObject o;
    o.insert(QStringLiteral("ok"),    1);
    o.insert(QStringLiteral("ev"),    QStringLiteral("alarms"));
    o.insert(QStringLiteral("maxId"), model.maxId());
    o.insert(QStringLiteral("rows"),  arr);
    sendJson(sock, o);
}

void SyncServer::cmdRecords(QTcpSocket* sock, const QHash<QString, QString>& q)
{
    const int since = q.value(QStringLiteral("since"), QStringLiteral("0")).toInt();
    const int limit = q.value(QStringLiteral("limit"), QStringLiteral("200")).toInt();

    RecordModel model;
    const QList<RecordRow> rows = model.querySince(since, limit);

    QJsonArray arr;
    for (const RecordRow& r : rows) {
        QJsonObject j;
        j.insert(QStringLiteral("id"),        r.id);
        j.insert(QStringLiteral("channelNo"), r.channelNo);
        j.insert(QStringLiteral("path"),      r.path);
        j.insert(QStringLiteral("startTime"), r.startTime);
        j.insert(QStringLiteral("endTime"),   r.endTime);
        j.insert(QStringLiteral("size"),      r.size);
        arr.append(j);
    }

    QJsonObject o;
    o.insert(QStringLiteral("ok"),    1);
    o.insert(QStringLiteral("ev"),    QStringLiteral("records"));
    o.insert(QStringLiteral("maxId"), model.maxId());
    o.insert(QStringLiteral("rows"),  arr);

    // ★ id 全集：客户端据此对账，删掉自己多出来的镜像行。
    //   没有它，增量同步只增不减 —— 板端删了记录，PC 端永远留着（两页不同步）。
    QJsonArray idsAll;
    for (int id : model.allIds())
        idsAll.append(id);
    o.insert(QStringLiteral("idsAll"), idsAll);

    sendJson(sock, o);
}

// ------------------------------------------------------------
//  时间同步：PC 把本机时间写进板端
//
//  为什么需要：板端 RTC 是 1970（无电池/未初始化），又访问不到外网 NTP
//  （实测 ping ntp.aliyun.com 超时），`timedatectl` 显示 System clock synchronized: no。
//  于是每次开机时钟都错，实测偏 5h24m —— 录像文件名与 t_record 时间跟着全错，
//  两端"录制时间一样但都不是北京时间"。
//  PC 连上 SyncServer 就下发一次，板端 settimeofday + 回写 RTC。
// ------------------------------------------------------------
void SyncServer::cmdTimeSync(QTcpSocket* sock, const QHash<QString, QString>& q)
{
    QJsonObject o;
    o.insert(QStringLiteral("ev"), QStringLiteral("time"));

    const qint64 epoch = q.value(QStringLiteral("epoch")).toLongLong();
    if (epoch < 1600000000LL) {                 // 早于 2020 视为非法值
        o.insert(QStringLiteral("ok"), 0);
        o.insert(QStringLiteral("err"), QStringLiteral("bad epoch"));
        sendJson(sock, o);
        return;
    }

#ifdef Q_OS_WIN
    // PC 端不处理校时（它自己是时间源）
    o.insert(QStringLiteral("ok"), 0);
    o.insert(QStringLiteral("err"), QStringLiteral("TIME is board-side only"));
    sendJson(sock, o);
    return;
#else
    struct timeval tv;
    tv.tv_sec  = static_cast<time_t>(epoch);
    tv.tv_usec = 0;
    const int rc = settimeofday(&tv, nullptr);

    if (rc == 0) {
        // 回写 RTC：电池有电的话，下次开机的起点就接近正确
        QProcess::startDetached(QStringLiteral("hwclock"), QStringList() << QStringLiteral("-w"));
        LogUtil::info("同步", QStringLiteral("已按 PC 时间校时：%1")
                      .arg(QDateTime::fromSecsSinceEpoch(epoch)
                           .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))));
    } else {
        o.insert(QStringLiteral("err"), QStringLiteral("settimeofday failed (需要 root)"));
    }

    o.insert(QStringLiteral("ok"), rc == 0 ? 1 : 0);
    sendJson(sock, o);
#endif
}

void SyncServer::cmdSettings(QTcpSocket* sock)
{
    QJsonObject kv;
    MySqlite* db = MySqlite::getInstance();
    if (db && db->isOpen()) {
        const QueryResult r = db->query(QStringLiteral("SELECT key, value FROM t_setting"));
        for (const QStringList& row : r.rows)
            kv.insert(row.value(0), row.value(1));
    }

    QJsonObject o;
    o.insert(QStringLiteral("ok"), 1);
    o.insert(QStringLiteral("ev"), QStringLiteral("settings"));
    o.insert(QStringLiteral("kv"), kv);
    sendJson(sock, o);
}

void SyncServer::cmdCtrl(QTcpSocket* sock, const QHash<QString, QString>& q)
{
    const QString pinName = q.value(QStringLiteral("pin")).toLower();
    const int val = q.value(QStringLiteral("val"), QStringLiteral("0")).toInt();

    QJsonObject o;
    const int gpio = Sync::pinFromName(pinName);
    SensorBus* bus = SensorBus::instance();

    if (gpio < 0) {
        o.insert(QStringLiteral("ok"), 0);
        o.insert(QStringLiteral("err"), QStringLiteral("unknown pin: %1").arg(pinName));
        sendJson(sock, o);
        return;
    }
    if (!bus->isReady()) {
        o.insert(QStringLiteral("ok"), 0);
        o.insert(QStringLiteral("err"), QStringLiteral("GPIO 未初始化"));
        sendJson(sock, o);
        return;
    }

    // 蜂鸣器是低电平触发（写 0 才响），这里做一次语义翻转：
    // 客户端只说"响/不响"，硬件极性归板端自己管，PC 端不该知道这种事。
    const bool level = (pinName == QLatin1String("buzzer")) ? (val == 0) : (val != 0);
    bus->setPin(gpio, level);

    LogUtil::info("同步", QStringLiteral("远程控制 %1(val=%2) → gpio%3 写 %4")
                          .arg(pinName).arg(val).arg(gpio).arg(level ? 1 : 0));

    o.insert(QStringLiteral("ok"), 1);
    o.insert(QStringLiteral("ev"), QStringLiteral("ctrl"));
    o.insert(QStringLiteral("pin"), pinName);
    o.insert(QStringLiteral("val"), val);
    sendJson(sock, o);
}

void SyncServer::cmdSet(QTcpSocket* sock, const QHash<QString, QString>& q)
{
    const QString key = q.value(QStringLiteral("key")).trimmed();
    const QString val = q.value(QStringLiteral("val")).trimmed();

    QJsonObject o;
    if (key.isEmpty()) {
        o.insert(QStringLiteral("ok"), 0);
        o.insert(QStringLiteral("err"), QStringLiteral("missing key"));
        sendJson(sock, o);
        return;
    }

    // ★ 走 DataSource 统一入口：写配置 + 镜像（阈值/OLED）+ emit settingChanged
    //   （广播由构造函数里的 connect 负责推给所有 PC）。
    //   原来直接 SettingUtil::set 只写库：板端界面不刷新、也没有广播回 PC，
    //   表现为"PC 布防只有小程序同步、板端开关不动"。
    DataSource::instance()->applyRemoteSetting(key, val);
    const bool ok = true;
    LogUtil::info("同步", QStringLiteral("远程改配置 %1 = %2").arg(key).arg(val));

    o.insert(QStringLiteral("ok"), ok ? 1 : 0);
    o.insert(QStringLiteral("ev"), QStringLiteral("set"));
    o.insert(QStringLiteral("key"), key);
    o.insert(QStringLiteral("val"), val);
    sendJson(sock, o);
}

// ------------------------------------------------------------
void SyncServer::cmdDelete(QTcpSocket* sock, const QHash<QString, QString>& q, bool isRange)
{
    const QString table = q.value(QStringLiteral("table")).toLower();

    QJsonObject o;
    o.insert(QStringLiteral("ev"), QStringLiteral("del"));
    o.insert(QStringLiteral("table"), table);

    if (table != QLatin1String("alarm") && table != QLatin1String("record")) {
        o.insert(QStringLiteral("ok"), 0);
        o.insert(QStringLiteral("err"), QStringLiteral("unknown table: %1").arg(table));
        sendJson(sock, o);
        return;
    }

    int affected = 0;

    if (isRange) {
        const QString begin = q.value(QStringLiteral("begin"));
        const QString end   = q.value(QStringLiteral("end"));
        if (begin.isEmpty() || end.isEmpty()) {
            o.insert(QStringLiteral("ok"), 0);
            o.insert(QStringLiteral("err"), QStringLiteral("missing begin/end"));
            sendJson(sock, o);
            return;
        }
        if (table == QLatin1String("alarm")) {
            AlarmModel m;
            affected = m.removeRange(begin, end);
        } else {
            // 板端的录像文件在本地磁盘上，删库行顺带把文件也删掉，
            // 否则 eMMC 会被"看不见的录像"慢慢占满（PC 端删的只是镜像行）
            RecordModel m;
            const QList<int> before = m.allIds();       // 删前快照（用于算被删 id）
            const QStringList paths = m.removeRange(begin, end);
            for (const QString& p : paths)
                QFile::remove(p);
            affected = paths.size();

            // 广播被删 id：多个 PC 同时在线时，别的 PC 也要跟着删
            const QList<int> after = m.allIds();
            QList<int> gone;
            for (int x : before)
                if (!after.contains(x)) gone.append(x);
            if (!gone.isEmpty()) broadcastRecordDeleted(gone);
        }
    } else {
        const int id = q.value(QStringLiteral("id"), QStringLiteral("0")).toInt();
        if (id <= 0) {
            o.insert(QStringLiteral("ok"), 0);
            o.insert(QStringLiteral("err"), QStringLiteral("bad id"));
            sendJson(sock, o);
            return;
        }
        if (table == QLatin1String("alarm")) {
            AlarmModel m;
            affected = m.remove(id) ? 1 : 0;
        } else {
            RecordModel m;
            const QList<RecordRow> rows = m.list(0, 2000);
            for (const RecordRow& r : rows) {
                if (r.id == id) {
                    QFile::remove(r.path);
                    break;
                }
            }
            affected = m.remove(id) ? 1 : 0;
            if (affected > 0) broadcastRecordDeleted({ id });
        }
    }

    if (affected < 0) affected = 0;
    LogUtil::info("同步", QStringLiteral("远程删除 %1（%2）→ %3 条")
                          .arg(table).arg(isRange ? QStringLiteral("按时段")
                                                  : QStringLiteral("单条"))
                          .arg(affected));
    o.insert(QStringLiteral("ok"), 1);
    o.insert(QStringLiteral("count"), affected);
    sendJson(sock, o);
}

// ------------------------------------------------------------
//  发送
// ------------------------------------------------------------
void SyncServer::sendJson(QTcpSocket* sock, const QJsonObject& obj)
{
    if (!sock || sock->state() != QAbstractSocket::ConnectedState) return;
    QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    line.append('\n');
    sock->write(line);
}

void SyncServer::broadcast(const QJsonObject& obj)
{
    for (QTcpSocket* s : m_clients)
        sendJson(s, obj);
}

// ------------------------------------------------------------
//  P3 音频：板端录音 → 广播给 PC；PC 端 TTS 命令 → 板端放音
// ------------------------------------------------------------
void SyncServer::sendAudio(const QByteArray& pcm)
{
    if (m_clients.isEmpty() || pcm.isEmpty())
        return;
    broadcast(Sync::audioToJson(pcm));
}

void SyncServer::sendAudioEnd()
{
    if (m_clients.isEmpty())
        return;
    QJsonObject o;
    o.insert(QStringLiteral("ev"), Sync::evAudioEnd());
    broadcast(o);
}

// 注册用户广播（板端注册 / 收到 PC 注册后都调一次），PC 端 handleMessage 收到写自己库
void SyncServer::broadcastUser(const QString& account, const QString& md5, const QString& name)
{
    if (m_clients.isEmpty())
        return;
    QJsonObject o;
    o.insert(QStringLiteral("ev"), QStringLiteral("user"));
    o.insert(QStringLiteral("account"), account);
    o.insert(QStringLiteral("md5"), md5);
    o.insert(QStringLiteral("name"), name);
    broadcast(o);
}

// 配置变更广播：板端改的（触摸屏/小程序/PC 的 SET 回环）推给所有 PC
void SyncServer::broadcastSetting(const QString& key, const QString& value)
{
    if (m_clients.isEmpty() || key.isEmpty())
        return;
    QJsonObject o;
    o.insert(QStringLiteral("ev"),  QStringLiteral("setting"));
    o.insert(QStringLiteral("key"), key);
    o.insert(QStringLiteral("val"), value);
    broadcast(o);
}

// 录像删除广播：板端（触摸屏删除 / 收到 PC 的 DEL）删完就推一次，
// PC 端 handleMessage 收到后只删本地镜像行（文件已由板端删掉）。
void SyncServer::broadcastRecordDeleted(const QList<int>& ids)
{
    if (m_clients.isEmpty() || ids.isEmpty())
        return;
    QJsonArray arr;
    for (int id : ids)
        arr.append(id);
    QJsonObject o;
    o.insert(QStringLiteral("ev"),  QStringLiteral("record_del"));
    o.insert(QStringLiteral("ids"), arr);
    broadcast(o);
}

void SyncServer::cmdTts(QTcpSocket* sock, const QHash<QString, QString>& q)
{
    const QByteArray pcm = QByteArray::fromBase64(q.value(QStringLiteral("data")).toLatin1());
    const int rate = q.value(QStringLiteral("rate"), QStringLiteral("16000")).toInt();

    QJsonObject o;
    o.insert(QStringLiteral("ev"), QStringLiteral("tts"));

    // 语音页可勾选"语音播报"；关掉时只回文本不发声（照常回 ok，别让 PC 端报错）
    if (!SettingUtil::getBool(QStringLiteral("voice.tts.enable"), true)) {
        o.insert(QStringLiteral("ok"), 1);
        o.insert(QStringLiteral("skip"), 1);
        sendJson(sock, o);
        return;
    }

    if (pcm.isEmpty()) {
        o.insert(QStringLiteral("ok"), 0);
        o.insert(QStringLiteral("err"), QStringLiteral("TTS 数据为空"));
        sendJson(sock, o);
        return;
    }

    AudioLink* al = AudioLink::instance();
    if (!al->playReady())
        al->probe();
    const bool ok = al->playPcm(pcm, rate > 0 ? rate : 16000);
    o.insert(QStringLiteral("ok"), ok ? 1 : 0);
    if (!ok)
        o.insert(QStringLiteral("err"), al->lastError());
    sendJson(sock, o);
}

// ------------------------------------------------------------
//  定时广播 + 采集线程接入
// ------------------------------------------------------------
void SyncServer::onSample(const SensorSample& s)
{
    m_lastSample = s;
    m_hasSample  = true;
}

void SyncServer::onBroadcastTick()
{
    if (m_clients.isEmpty() || !m_hasSample)
        return;

    QJsonObject o = Sync::sampleToJson(m_lastSample);
    o.insert(QStringLiteral("ev"), QStringLiteral("snap"));
    o.insert(QStringLiteral("ok"), 1);
    broadcast(o);
}

void SyncServer::onNewAlarm(const AlarmRow& a)
{
    if (m_clients.isEmpty()) return;

    // 顺带把新增报警单独推一条：客户端不必每秒问 ALARMS，
    // 只在断线重连时用 since 补差量。
    QJsonObject r;
    r.insert(QStringLiteral("id"),        a.id);
    r.insert(QStringLiteral("type"),      a.type);
    r.insert(QStringLiteral("deviceId"),  a.deviceId);
    r.insert(QStringLiteral("channelId"), a.channelId);
    r.insert(QStringLiteral("detail"),    a.detail);
    r.insert(QStringLiteral("status"),    a.status);
    r.insert(QStringLiteral("handleBy"),  a.handleBy);
    r.insert(QStringLiteral("handleTime"),a.handleTime);
    r.insert(QStringLiteral("createTime"),a.createTime);

    QJsonArray arr;
    arr.append(r);

    QJsonObject o;
    o.insert(QStringLiteral("ok"),  1);
    o.insert(QStringLiteral("ev"),  QStringLiteral("alarms"));
    o.insert(QStringLiteral("rows"), arr);
    broadcast(o);
}
