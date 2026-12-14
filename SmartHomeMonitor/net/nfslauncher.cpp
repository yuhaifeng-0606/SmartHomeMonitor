#include "net/nfslauncher.h"

#include "core/logutil.h"
#include "core/storagepath.h"
#include "core/settingutil.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>
#include <QProcess>
#include <QTcpSocket>
#include <QTimer>

NfsLauncher* NfsLauncher::instance()
{
    static NfsLauncher* s = nullptr;
    if (!s)
        s = new NfsLauncher();
    return s;
}

NfsLauncher::NfsLauncher(QObject* parent) : QObject(parent)
{
    setObjectName(QStringLiteral("NfsLauncher"));
}

bool NfsLauncher::portListening() const
{
    QTcpSocket s;
    s.connectToHost(QStringLiteral("127.0.0.1"), 2049);
    const bool ok = s.waitForConnected(300);
    if (ok)
        s.disconnectFromHost();
    return ok;
}

bool NfsLauncher::isServing() const
{
    if (m_proc && m_proc->state() == QProcess::Running)
        return true;
    return portListening();
}

QString NfsLauncher::findExe() const
{
    // bin/SmartHomeMonitor.exe 的上一级就是工程根，tools/nfs 在那里
    const QString exe = QDir(QCoreApplication::applicationDirPath())
                            .absoluteFilePath(QStringLiteral("../tools/nfs/WinNFSd.exe"));
    const QFileInfo fi(exe);
    return fi.exists() ? fi.canonicalFilePath() : QString();
}

QString NfsLauncher::shareRoot() const
{
    // 与 StoragePath 的 nasLocal 保持一致（D:/…/SmartHomeData）；
    // WinNFSd 习惯反斜杠路径
    QString root = StoragePath::nasLocal();
    if (root.isEmpty())
        return QString();
    root.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return QDir::toNativeSeparators(root);
}

QString NfsLauncher::lanIp() const
{
    QString fallback;
    for (const QNetworkInterface& ni : QNetworkInterface::allInterfaces()) {
        const auto flags = ni.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning))
            continue;
        if (flags & QNetworkInterface::IsLoopBack)
            continue;
        for (const QNetworkAddressEntry& e : ni.addressEntries()) {
            const QHostAddress a = e.ip();
            if (a.protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            const QString s = a.toString();
            if (s.startsWith(QLatin1String("192.168.14.")))   // 与板端同网段优先
                return s;
            if (fallback.isEmpty())
                fallback = s;
        }
    }
    return fallback;
}

void NfsLauncher::start()
{
#ifndef Q_OS_WIN
    // 板端（Linux）自己就是被挂载方，不需要起 NFS 服务
    m_disabled = true;
    return;
#else
    if (m_disabled)
        return;

    if (!m_watch) {
        m_watch = new QTimer(this);
        m_watch->setInterval(30 * 1000);           // 30 秒自愈一次
        connect(m_watch, &QTimer::timeout, this, &NfsLauncher::ensureRunning);
    }

    // 用户可能已经手动跑了 start-nfs.bat：那就只挂自愈看门狗，不重复起进程
    if (!isServing())
        ensureRunning();

    if (!m_disabled && !m_watch->isActive())
        m_watch->start();
#endif
}

void NfsLauncher::ensureRunning()
{
#ifdef Q_OS_WIN
    if (m_disabled)
        return;

    if (m_proc && m_proc->state() == QProcess::Running)
        return;

    if (portListening()) {
        // 已有别的实例在服务（手动 bat 起的），只要它活着就不用管
        LogUtil::info("存储", QStringLiteral("NFS 已在运行（端口 2049），交由现有进程服务"));
        return;
    }

    const QString exe = findExe();
    if (exe.isEmpty()) {
        m_disabled = true;
        m_lastError = QStringLiteral("找不到 tools/nfs/WinNFSd.exe");
        LogUtil::warn("存储", QStringLiteral("未找到 WinNFSd，录像将无法直写 PC（%1）").arg(m_lastError));
        return;
    }

    const QString root = shareRoot();
    if (root.isEmpty() || !QDir(root).exists()) {
        m_disabled = true;
        m_lastError = QStringLiteral("共享目录不存在：%1").arg(root);
        LogUtil::warn("存储", m_lastError);
        return;
    }

    const QString ip = lanIp();
    if (ip.isEmpty()) {
        m_lastError = QStringLiteral("没找到本机局域网 IPv4");
        LogUtil::warn("存储", m_lastError);
        return;
    }

    if (!m_proc) {
        m_proc = new QProcess(this);
        m_proc->setProcessChannelMode(QProcess::MergedChannels);
        // ★ 不要 closeWriteChannel()：stdin 保持打开，WinNFSd 才不会空转
    }

    // -addr <本机 IP> <共享根目录> /nas   （别名必须是 /nas，板端按它挂载）
    const QStringList args{ QStringLiteral("-addr"), ip, root, QStringLiteral("/nas") };
    m_proc->start(exe, args);

    if (!m_proc->waitForStarted(3000)) {
        m_lastError = m_proc->errorString();
        LogUtil::warn("存储", QStringLiteral("WinNFSd 启动失败：%1").arg(m_lastError));
        return;
    }

    LogUtil::info("存储", QStringLiteral("已启动 NFS 服务：%1 → /nas（%2）").arg(root, ip));
#endif
}
