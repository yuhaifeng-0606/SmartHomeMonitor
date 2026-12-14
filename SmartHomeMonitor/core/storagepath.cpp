#include "core/storagepath.h"
#include "core/netconfig.h"
#include "core/settingutil.h"
#include "core/logutil.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStringList>
#include <QTextStream>

namespace StoragePath {

// ------------------------------------------------------------
//  默认值
// ------------------------------------------------------------
static const char* kDefaultNasRoot  = "/mnt/nas";
static const char* kDefaultUsbRoot  = "/media/usb0";
static const char* kDefaultForce    = "none";

// 缓存：10 秒内不重复读 /proc/mounts（录像线程可能每帧都问）
static Info  g_cache;
static qint64 g_cacheMs = 0;
static const int kCacheTtlMs = 10000;

// ------------------------------------------------------------
//  配置读写（复用 NetConfig 的 network.ini，一个文件管完）
// ------------------------------------------------------------
QString iniPath()
{
    return NetConfig::iniPath();
}

static QSettings* ini()
{
    static QSettings* s = nullptr;
    if (!s) {
        const QFileInfo fi(iniPath());
        QDir().mkpath(fi.absolutePath());
        s = new QSettings(fi.absoluteFilePath(), QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        s->setIniCodec("UTF-8");
#endif
    }
    return s;
}

static QString readCfg(const QString& key, const QString& def)
{
    // ★ 先 ini，再 t_setting（与 NetConfig 一致的优先级：ini 是真相源）
    const QString v = ini()->value(QStringLiteral("storage/") + key, QString()).toString().trimmed();
    if (!v.isEmpty())
        return v;
    const QString tv = SettingUtil::get(QStringLiteral("storage.") + key, QString()).trimmed();
    return tv.isEmpty() ? def : tv;
}

QString nasRoot()   { return readCfg(QStringLiteral("nasRoot"),  QString::fromLatin1(kDefaultNasRoot)); }
QString nasLocal()  { return readCfg(QStringLiteral("nasLocal"), QString()).replace(QLatin1Char('\\'), QLatin1Char('/')); }
QString usbRoot()   { return readCfg(QStringLiteral("usbRoot"),  QString::fromLatin1(kDefaultUsbRoot)); }
QString forceKind()
{
    const QString f = readCfg(QStringLiteral("force"), QString::fromLatin1(kDefaultForce)).toLower();
    if (f == QLatin1String("nas") || f == QLatin1String("usb") || f == QLatin1String("local"))
        return f;
    return QStringLiteral("none");
}

void save(const QString& key, const QString& value)
{
    ini()->setValue(QStringLiteral("storage/") + key, value);
    ini()->sync();
    SettingUtil::set(QStringLiteral("storage.") + key, value);
    invalidate();
}

void invalidate()
{
    g_cacheMs = 0;
}

// ------------------------------------------------------------
//  /proc/mounts 解析：返回 "挂载点 -> 文件系统类型" 列表
//  只做文本读取，**绝不 stat/写目标目录**（NFS 掉线时那些调用会阻塞）
// ------------------------------------------------------------
struct MountEntry { QString point; QString fstype; };

static QList<MountEntry> readMounts()
{
    QList<MountEntry> list;
    QFile f(QStringLiteral("/proc/mounts"));
    if (!f.open(QIODevice::ReadOnly))
        return list;                      // Windows 上没有这个文件 → 空表 → 走 local

    // ★ 这里必须用 readAll + split，**不能用 QTextStream 逐行**：
    //   /proc 下文件的 size 是 0，QTextStream::atEnd() 在部分 Qt 版本上会直接返回 true，
    //   结果整表为空 —— 现象就是"明明 mount 上了，程序却判定 NAS 不可用"（实测踩到）。
    const QByteArray raw = f.readAll();
    f.close();

    const QList<QByteArray> lines = raw.split('\n');
    for (const QByteArray& bl : lines) {
        const QString line = QString::fromLocal8Bit(bl).trimmed();
        if (line.isEmpty())
            continue;
        const QStringList p = line.split(QLatin1Char(' '), QString::SkipEmptyParts);
        if (p.size() < 3)
            continue;
        MountEntry e;
        e.point  = p.at(1);
        e.fstype = p.at(2);
        list.append(e);
    }
    return list;
}

static MountEntry findMount(const QList<MountEntry>& mounts, const QString& point)
{
    for (const MountEntry& e : mounts) {
        if (QDir::cleanPath(e.point) == QDir::cleanPath(point))
            return e;
    }
    return MountEntry();
}

// 网络文件系统的类型名（板端只编了 nfs/nfs4；cifs 未编进内核，见文档）
static bool isNetFs(const QString& fstype)
{
    return fstype == QLatin1String("nfs")
        || fstype == QLatin1String("nfs4")
        || fstype == QLatin1String("cifs")
        || fstype == QLatin1String("smbfs");
}

// 自动找 U 盘：常见挂载点下，文件系统是 vfat/ext4/exfat 且**不在 eMMC 根上**
static QString findUsb(const QList<MountEntry>& mounts)
{
    // 1) 配置里指定的优先
    const QString cfg = usbRoot();
    if (!cfg.isEmpty()) {
        const MountEntry e = findMount(mounts, cfg);
        if (!e.point.isEmpty())
            return e.point;
    }
    // 2) 扫常见目录（udisks / mount 手挂 都可能落在不同位置）
    const QStringList cands = {
        QStringLiteral("/media/usb0"),  QStringLiteral("/media/usb1"),
        QStringLiteral("/media/sda1"),  QStringLiteral("/media/mmcblk0p1"),
        QStringLiteral("/mnt/usb"),     QStringLiteral("/run/media/usb0")
    };
    for (const QString& c : cands) {
        const MountEntry e = findMount(mounts, c);
        if (!e.point.isEmpty() && (e.fstype == QLatin1String("vfat")
                                || e.fstype == QLatin1String("ext4")
                                || e.fstype == QLatin1String("exfat")
                                || e.fstype == QLatin1String("ext2")))
            return e.point;
    }
    return QString();
}

// ------------------------------------------------------------
//  探测
// ------------------------------------------------------------
Info current()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (g_cacheMs > 0 && (now - g_cacheMs) < kCacheTtlMs && !g_cache.root.isEmpty())
        return g_cache;

    Info info;
    const QString force = forceKind();
    const QList<MountEntry> mounts = readMounts();

    // ---- 1) NAS（首选）----
    const QString nas = nasRoot();
    bool nasOk = false;
    if (!nas.isEmpty()) {
        const MountEntry e = findMount(mounts, nas);
        nasOk = !e.point.isEmpty() && isNetFs(e.fstype);
    }
    if (force == QLatin1String("local"))
        nasOk = false;

    if (nasOk) {
        info.kind       = QStringLiteral("nas");
        info.kindLabel  = QStringLiteral("网络盘(NAS)");
        info.root       = nas;
        info.detail     = QStringLiteral("已挂载 %1（PC 共享目录），录像直写 PC，不占 eMMC")
                              .arg(nas);
    } else if (force == QLatin1String("nas")) {
        // 强制 NAS 但没挂上：仍然指向 NAS，让上层报错而不是偷偷写 eMMC
        info.kind       = QStringLiteral("nas");
        info.kindLabel  = QStringLiteral("网络盘(NAS)");
        info.root       = nas;
        info.detail     = QStringLiteral("强制 NAS 但 %1 未挂载（force=nas），写入会失败").arg(nas);
        info.degraded   = true;
    } else {
        // ---- 2) U 盘 ----
        const QString usb = findUsb(mounts);
        if (!usb.isEmpty() && force != QLatin1String("local")) {
            info.kind      = QStringLiteral("usb");
            info.kindLabel = QStringLiteral("U 盘");
            info.root      = usb;
            info.detail    = QStringLiteral("NAS 不可用，落 U 盘 %1").arg(usb);
            info.degraded  = true;
        } else {
            // ---- 3) 本机 ----
            info.kind      = QStringLiteral("local");
            info.kindLabel = QStringLiteral("本机存储");
            info.root      = SettingUtil::dataDir();
            info.detail    = QStringLiteral("NAS/U 盘都不可用，落本机（板端=写 eMMC，注意寿命）");
            info.degraded  = true;
        }
    }

    info.root        = QDir::cleanPath(info.root);
    info.recordDir   = info.root + QStringLiteral("/record");
    info.snapshotDir = info.root + QStringLiteral("/snapshot");

    g_cache   = info;
    g_cacheMs = now;
    return info;
}

QString recordDir()   { return current().recordDir; }
QString snapshotDir() { return current().snapshotDir; }

bool ensureDirs()
{
    const Info info = current();
    bool ok = true;
    if (!QDir().mkpath(info.recordDir)) {
        ok = false;
        LogUtil::warn("存储", QStringLiteral("建目录失败：%1").arg(info.recordDir));
    }
    if (!QDir().mkpath(info.snapshotDir)) {
        ok = false;
        LogUtil::warn("存储", QStringLiteral("建目录失败：%1").arg(info.snapshotDir));
    }
    return ok;
}

// ------------------------------------------------------------
//  PC 端回放：板端路径 → 本机路径
// ------------------------------------------------------------
bool isRemotePath(const QString& path)
{
    const QString nas = nasRoot();
    if (nas.isEmpty() || path.isEmpty())
        return false;
    return path == nas || path.startsWith(nas + QLatin1Char('/'));
}

QString localize(const QString& recordedPath)
{
#if !defined(Q_OS_WIN)
    // ★ 只在 PC 端做映射（2026-12-08 修）
    //   板子上 /mnt/nas 就是真实的挂载点，avformat 直接能读；
    //   以前没分角色，板端也被换成了 D:/Graduation_project/SmartHomeData/... —— 那个路径
    //   只存在于 Windows，板上必然 avformat_open_input 失败，
    //   用户看到的现象就是"点了播放一直停在'正在播放…'、进度 00:00"。
    Q_UNUSED(recordedPath);
    return recordedPath;
#else
    if (recordedPath.isEmpty())
        return recordedPath;

    const QString nas   = nasRoot();
    const QString local = nasLocal();
    if (nas.isEmpty() || local.isEmpty())
        return recordedPath;

    if (!isRemotePath(recordedPath))
        return recordedPath;

    // /mnt/nas/record/x.mkv → <nasLocal>/record/x.mkv
    QString rel = recordedPath.mid(nas.length());
    while (rel.startsWith(QLatin1Char('/')))
        rel.remove(0, 1);

    QString out = local;
    if (!out.endsWith(QLatin1Char('/')))
        out += QLatin1Char('/');
    out += rel;
    return QDir::cleanPath(out).replace(QLatin1Char('\\'), QLatin1Char('/'));
#endif
}

// ------------------------------------------------------------
//  自检：写 64KB 探针 → 回读校验 → 删除 → 测速
//  （这是唯一会真的碰磁盘的地方，只在 --storage 命令里调用）
// ------------------------------------------------------------
bool selfTest(QString* report)
{
    QStringList lines;
    const Info info = current();

    const QList<MountEntry> allMounts = readMounts();
    QStringList netMounts;
    for (const MountEntry& e : allMounts) {
        if (isNetFs(e.fstype))
            netMounts << (e.point + QLatin1Char('(') + e.fstype + QLatin1Char(')'));
    }

    lines << QStringLiteral("kind      : %1").arg(info.kind);
    lines << QStringLiteral("root      : %1").arg(info.root);
    lines << QStringLiteral("record    : %1").arg(info.recordDir);
    lines << QStringLiteral("snapshot  : %1").arg(info.snapshotDir);
    lines << QStringLiteral("detail    : %1").arg(info.detail);
    lines << QStringLiteral("degraded  : %1").arg(info.degraded ? "yes" : "no");
    lines << QStringLiteral("nasRoot   : %1").arg(nasRoot());
    lines << QStringLiteral("nasLocal  : %1").arg(nasLocal());
    lines << QStringLiteral("force     : %1").arg(forceKind());
    lines << QStringLiteral("mounts(net): %1  (total entries: %2)")
                 .arg(netMounts.isEmpty() ? QStringLiteral("(none)")
                                          : netMounts.join(QStringLiteral(", ")))
                 .arg(allMounts.size());
    // 回放映射的实证：板端路径能不能换成本机路径（换不出来 = 远程回放会打不开文件）
    lines << QStringLiteral("localize  : /mnt/nas/record/ch1_test.mkv -> %1")
                 .arg(localize(QStringLiteral("/mnt/nas/record/ch1_test.mkv")));

    bool ok = ensureDirs();
    if (!ok) {
        lines << QStringLiteral("RESULT    : FAIL (建目录失败)");
        if (report) *report = lines.join(QLatin1Char('\n'));
        return false;
    }

    // 写 → 回读 → 删
    const QString probe = info.recordDir + QStringLiteral("/_probe.bin");
    const int bytes = 64 * 1024;
    QByteArray payload(bytes, '\0');
    for (int i = 0; i < bytes; ++i)
        payload[i] = char((i * 37) & 0xFF);

    QElapsedTimer t;
    t.start();
    QFile f(probe);
    bool wOk = f.open(QIODevice::WriteOnly);
    if (wOk) {
        wOk = (f.write(payload) == bytes);
        f.flush();
        f.close();
    }
    const qint64 wMs = t.elapsed();

    bool rOk = false;
    QByteArray back;
    if (wOk) {
        QFile rf(probe);
        if (rf.open(QIODevice::ReadOnly)) {
            back = rf.readAll();
            rf.close();
        }
        rOk = (back == payload);
    }
    QFile::remove(probe);

    lines << QStringLiteral("write     : %1  (%2 ms / 64KB)")
                 .arg(wOk ? "ok" : "FAIL").arg(wMs);
    lines << QStringLiteral("readback  : %1  (%2 bytes)")
                 .arg(rOk ? "ok" : "FAIL").arg(back.size());
    ok = ok && wOk && rOk;
    lines << QStringLiteral("RESULT    : %1").arg(ok ? "PASS" : "FAIL");

    if (report) *report = lines.join(QLatin1Char('\n'));
    return ok;
}

} // namespace StoragePath
