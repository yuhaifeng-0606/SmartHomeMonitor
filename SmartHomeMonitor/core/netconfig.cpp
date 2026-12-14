#include "core/netconfig.h"
#include "core/settingutil.h"
#include "core/logutil.h"
#include "core/syncprotocol.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QUdpSocket>
#include <QNetworkInterface>
#include <QNetworkAddressEntry>
#include <QHostAddress>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>

namespace NetConfig {

// ------------------------------------------------------------
//  内置默认值（只有 ini 和 t_setting 都没有时才用到）
// ------------------------------------------------------------
static const char* kDefaultHost         = "auto";
static const char* kDefaultFallbackHost = "192.168.14.99";
static const char* kDefaultPort         = "9500";

// ------------------------------------------------------------
//  QSettings 是重量级对象，缓存一份；save() 时 sync() 落盘
// ------------------------------------------------------------
static QSettings* g_ini = nullptr;

static QSettings* ini()
{
    if (g_ini)
        return g_ini;

    const QFileInfo fi(iniPath());
    QDir().mkpath(fi.absolutePath());
    g_ini = new QSettings(fi.absoluteFilePath(), QSettings::IniFormat);

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    g_ini->setIniCodec("UTF-8");   // 注释里带中文，不设会读成乱码
#endif
    return g_ini;
}

QString iniPath()
{
    // 跟 exe 放一起：板端是 /root/SmartHomeMonitor/bin/config/network.ini
    // 用绝对路径而不是 QStandardPaths，是为了让人能直接 scp 上去改
    return QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("config/network.ini"));
}

void ensureIni()
{
    const QFileInfo fi(iniPath());
    if (fi.exists() && fi.size() > 0)
        return;

    QDir().mkpath(fi.absolutePath());

    // 从旧版本（只有 t_setting、没有 ini）迁移：把当时用的地址当成兜底值，
    // host 仍然写成 auto —— 这样既不会突然连不上（有 fallback 兜着），
    // 又获得了"局域网变了也能自己找回来"的能力。
    QString oldHost = SettingUtil::get(QStringLiteral("sync.host"), QString()).trimmed();
    if (oldHost.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
        oldHost.clear();
    if (oldHost.isEmpty())
        oldHost = QString::fromLatin1(kDefaultFallbackHost);

    int oldPort = SettingUtil::getInt(QStringLiteral("sync.port"), Sync::DefaultPort);
    if (oldPort <= 0 || oldPort > 65535)
        oldPort = Sync::DefaultPort;

    // 手写模板而不是 QSettings 写：要带注释，QSettings 不支持写注释
    QFile f(fi.absoluteFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        LogUtil::warn("网络", QStringLiteral("无法创建 %1：%2")
                      .arg(iniPath()).arg(f.errorString()));
        return;
    }

    QString txt = QStringLiteral(
"; ============================================================\n"
";  SmartHomeMonitor 网络配置（板端 / PC 端共用同一份格式）\n"
";  改完需要重启程序才生效：\n"
";       板端  systemctl restart smarthomemonitor\n"
";       PC 端 关掉界面重开（或直接在「系统设置 -> 数据同步」里点立即连接）\n"
";  界面上改的值会写回本文件，手改本文件等价于在界面上改。\n"
"; ============================================================\n"
"\n"
"[sync]\n"
"; 板端地址。填 auto = 启动时用 UDP 广播自动找板子（路由器换了/DHCP 换 IP 都\n"
"; 不用改）。已知固定 IP 时直接填，例如 192.168.14.99\n"
"host=auto\n"
"\n"
"; PC 端要连的端口\n"
"port=%2\n"
"\n"
"; 只在板端生效：对外提供数据服务的监听端口（必须与上面的 port 一致）\n"
"listenPort=%2\n"
"\n"
"; 找不到就广播发现（1 开 / 0 关）。关掉后只用配置里的 host，不做自动兜底\n"
"autoDiscover=1\n"
"\n"
"; auto 模式发现失败、或手填 IP 连不上时的兜底地址\n"
"fallbackHost=%1\n"
"\n"
"; ============================================================\n"
";  存储落点（DESIGN §3.6）—— 大文件不落开发板\n"
";   正确方向：PC 把目录共享出去 → 板子挂到 /mnt/nas → 采集线程直接写\n"
";             /mnt/nas/record/xxx.mkv（文件其实一直在 PC 上，PC 本地能直接播）\n"
";   ★ 不要反过来在板子上起 Samba/NFS 让 PC 去挂：录像先落 eMMC 再被拉走，\n"
";     等于每段视频写两次闪存；smbd 还会和采集线程抢 528MHz 的 CPU。\n"
"; ============================================================\n"
"\n"
"[storage]\n"
"; 板端：PC 共享目录挂到哪儿（与 net/nas-mount.sh 里的挂载点一致）\n"
"nasRoot=/mnt/nas\n"
"\n"
"; 只在板端生效：PC 的地址（共享目录在 PC 上）。填一次固定 IP 就能开机自动挂；\n"
"; 主程序连上 PC 时会自动把真实 IP 写进 /run/smarthome/pc.ip，那边优先级更高，\n"
"; 所以 DHCP 换了 IP 也不用改这里。\n"
"pcHost=192.168.14.51\n"
"\n"
"; 只在板端生效：PC 端 NFS 导出的共享名（WinNFSd 的导出别名，见 tools/nfs/start-nfs.bat）\n"
"pcShare=/nas\n"
"\n"
"; PC 端：上面那个共享目录在本机对应的真实路径（回放页用它把\n"
";        /mnt/nas/record/xxx.mkv 换成本地路径直接播，零拷贝）\n"
";        Windows 填 D:/Graduation_project/SmartHomeData，Linux 填 /home/xxx/SmartHomeData\n"
"nasLocal=D:/Graduation_project/SmartHomeData\n"
"\n"
"; 没网/答辩没带笔记本时的备选：U 盘挂载点（留空则自动扫 /media/*）\n"
"usbRoot=/media/usb0\n"
"\n"
"; 强制某一级，调试/演示用：none=自动  nas=只认网络盘  usb=只认U盘  local=只写本机\n"
"force=none\n")
        .arg(oldHost).arg(oldPort);

    f.write(txt.toUtf8());
    f.close();

    if (g_ini) { delete g_ini; g_ini = nullptr; }   // 让下次读到新内容
    LogUtil::info("网络", QStringLiteral("已生成默认网络配置：%1（host=auto，兜底 %2:%3）")
                  .arg(iniPath()).arg(oldHost).arg(oldPort));
}

// ------------------------------------------------------------
//  读
// ------------------------------------------------------------
static QString readStr(const QString& key, const QString& def)
{
    // ★ 真相源是 ini，t_setting 只做镜像。
    //   顺序不能反：旧版本把默认地址写进了 t_setting（'192.168.14.99'），
    //   如果 t_setting 优先，ini 里填的 auto 就永远被那个旧值盖掉 ——
    //   表现为"改了配置文件没反应"，最难查。
    const QString ik = QStringLiteral("sync/") + key.mid(key.indexOf(QLatin1Char('.')) + 1);

    const QString iv = ini()->value(ik, QString()).toString().trimmed();
    if (!iv.isEmpty())
        return iv;

    // ini 里没有（比如升级上来的旧安装，还没来得及 ensureIni）→ 用 t_setting
    const QString v = SettingUtil::get(key, QString()).trimmed();
    if (!v.isEmpty())
        return v;

    return def;
}

QString host()
{
    return readStr(QStringLiteral("sync.host"), QString::fromLatin1(kDefaultHost));
}

quint16 port()
{
    bool ok = false;
    const uint v = readStr(QStringLiteral("sync.port"),
                           QString::fromLatin1(kDefaultPort)).toUInt(&ok);
    return ok && v > 0 && v < 65536 ? quint16(v) : Sync::DefaultPort;
}

quint16 listenPort()
{
    bool ok = false;
    const uint v = readStr(QStringLiteral("sync.listenPort"),
                           QString::fromLatin1(kDefaultPort)).toUInt(&ok);
    return ok && v > 0 && v < 65536 ? quint16(v) : Sync::DefaultPort;
}

bool autoDiscover()
{
    const QString v = readStr(QStringLiteral("sync.autoDiscover"), QStringLiteral("1"));
    return v == QLatin1String("1") || v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
}

QString fallbackHost()
{
    return readStr(QStringLiteral("sync.fallbackHost"), QString::fromLatin1(kDefaultFallbackHost));
}

// ------------------------------------------------------------
//  写：两边一起写，避免"界面改了、ini 没改"
// ------------------------------------------------------------
void save(const QString& h, quint16 p)
{
    SettingUtil::set(QStringLiteral("sync.host"), h);
    SettingUtil::set(QStringLiteral("sync.port"), QString::number(p));

    // listenPort 只在板端有意义，但写进去也无害（PC 端不用它）
    ini()->setValue(QStringLiteral("sync/host"), h);
    ini()->setValue(QStringLiteral("sync/port"), p);
    ini()->sync();
}

// ------------------------------------------------------------
//  广播发现
// ------------------------------------------------------------
// 为什么不用 255.255.255.255：
//   多数路由器不转发受限广播，尤其是开了无线隔离的 AP。
//   按每张网卡的 IP | ~netmask 算出各自的子网广播地址逐张发，
//   在实验室这种"交换机 + 多网段"环境里命中率高得多。
static QList<QHostAddress> broadcastTargets()
{
    QList<QHostAddress> out;

    const QList<QNetworkInterface> nis = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& ni : nis) {
        const QNetworkInterface::InterfaceFlags f = ni.flags();
        if (!(f & QNetworkInterface::IsUp))       continue;
        if (f & QNetworkInterface::IsLoopBack)    continue;

        const QList<QNetworkAddressEntry> addrs = ni.addressEntries();
        for (const QNetworkAddressEntry& e : addrs) {
            const QHostAddress ip = e.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol) continue;
            if (ip.isLoopback())                                continue;

            const quint32 mask = e.netmask().toIPv4Address();
            const quint32 bcast = ip.toIPv4Address() | ~mask;
            const QHostAddress a(bcast);
            if (!out.contains(a))
                out.append(a);
        }
    }

    const QHostAddress all(QHostAddress::Broadcast);
    if (!out.contains(all))
        out.append(all);   // 兜底：受限广播
    return out;
}

bool discover(Endpoint* ep, int timeoutMs, QString* err)
{
    if (!ep)
        return false;

    QUdpSocket s;
    if (!s.bind(QHostAddress(QHostAddress::AnyIPv4), 0,
                QUdpSocket::DontShareAddress)) {
        if (err) *err = QStringLiteral("绑定本地 UDP 端口失败：%1").arg(s.errorString());
        return false;
    }

    const QByteArray probe = Sync::discoveryProbe().toUtf8();
    const QList<QHostAddress> targets = broadcastTargets();
    for (const QHostAddress& t : targets)
        s.writeDatagram(probe, t, Sync::DiscoveryPort);

    QElapsedTimer t;
    t.start();

    while (t.elapsed() < timeoutMs) {
        const int left = int(timeoutMs - t.elapsed());
        if (left <= 0)
            break;
        if (!s.waitForReadyRead(left))
            break;

        while (s.hasPendingDatagrams()) {
            QByteArray buf;
            buf.resize(int(s.pendingDatagramSize()));
            QHostAddress from;
            quint16 fromPort = 0;
            const qint64 n = s.readDatagram(buf.data(), buf.size(), &from, &fromPort);
            if (n <= 0)
                continue;

            // 回包有两种：JSON（新板子）或纯文本 "SMARTHOME_HERE <port>"（兼容）
            const QJsonDocument doc = QJsonDocument::fromJson(buf);
            if (doc.isObject()) {
                const QJsonObject o = doc.object();
                if (o.value(QStringLiteral("ev")).toString() != QLatin1String("hello"))
                    continue;
                QString ip = o.value(QStringLiteral("ip")).toString().trimmed();
                if (ip.isEmpty() || ip == QLatin1String("0.0.0.0"))
                    ip = from.toString();      // 板子不知道自己的 IP 时按"回包的源地址"算
                const int p = o.value(QStringLiteral("port")).toInt();
                ep->host = ip;
                ep->port = quint16(p > 0 && p < 65536 ? p : Sync::DefaultPort);
                ep->source = QStringLiteral("discovery");
                return true;
            }
        }
    }

    if (err)
        *err = QStringLiteral("no reply in %1 ms (%2 broadcast targets tried)")
               .arg(timeoutMs).arg(targets.size());
    return false;
}

Endpoint resolve(int timeoutMs)
{
    Endpoint ep;
    ep.port = port();

    const QString h = host();
    ep.host = h;
    ep.autoHost = (h.isEmpty() || h.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0);

    if (!ep.autoHost) {
        ep.source = QStringLiteral("config");
        return ep;
    }

    if (!autoDiscover()) {
        ep.host = fallbackHost();
        ep.source = QStringLiteral("fallback (autoDiscover=0)");
        return ep;
    }

    Endpoint found;
    found.port = ep.port;
    QString err;
    if (discover(&found, timeoutMs, &err)) {
        ep.host   = found.host;
        ep.port   = found.port;
        ep.source = QStringLiteral("discovery");
    } else {
        ep.host   = fallbackHost();
        ep.source = QStringLiteral("fallback (%1)").arg(err);
    }
    return ep;
}

// ------------------------------------------------------------
//  本机对外 IP
// ------------------------------------------------------------
QString localIp(const QString& preferSameAs)
{
    // 与对端同网段的优先级最高：板子上同时有 eth0(192.168.14.x) 和
    // wlan0 时，OLED 显示 192.168.14.99 才有意义，显示 wlan 的地址反而误导
    quint32 preferPrefix = 0;
    bool hasPrefer = false;
    if (!preferSameAs.isEmpty() && preferSameAs.compare(QLatin1String("auto")) != 0) {
        const quint32 v = QHostAddress(preferSameAs).toIPv4Address();
        if (v) { preferPrefix = v & 0xFFFF0000u; hasPrefer = true; }
    }

    QString firstNonLo;
    const QList<QNetworkInterface> nis = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& ni : nis) {
        const QNetworkInterface::InterfaceFlags f = ni.flags();
        if (!(f & QNetworkInterface::IsUp))    continue;
        if (f & QNetworkInterface::IsLoopBack) continue;

        const QList<QNetworkAddressEntry> addrs = ni.addressEntries();
        for (const QNetworkAddressEntry& e : addrs) {
            const QHostAddress ip = e.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol) continue;
            if (ip.isLoopback()) continue;
            if (hasPrefer && (ip.toIPv4Address() & 0xFFFF0000u) == preferPrefix)
                return ip.toString();
            if (firstNonLo.isEmpty())
                firstNonLo = ip.toString();
        }
    }
    return firstNonLo.isEmpty() ? QStringLiteral("0.0.0.0") : firstNonLo;
}

} // namespace NetConfig
