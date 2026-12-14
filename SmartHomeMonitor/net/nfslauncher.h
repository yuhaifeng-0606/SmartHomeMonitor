#ifndef NFSLAUNCHER_H
#define NFSLAUNCHER_H

// ============================================================
//  NfsLauncher —— PC 端自带的 NFS 服务守护（仅 Windows 生效）
//
//  为什么要有它：
//    板端录像直写 PC 共享目录（DESIGN §3.6）依赖 PC 上跑 WinNFSd。
//    以前靠 tools/nfs/start-nfs.bat 的 cmd 窗口启动，那个最小化窗口一旦被关
//    （实测死过三次），板端 /mnt/nas 就脱挂、录像落回 eMMC、PC 回放全部"文件缺失"。
//    把这件事交给 PC 端程序：程序活着 = NFS 活着，窗口不再参与。
//
//  关键约束（别改成 startDetached）：
//    WinNFSd 有交互命令循环，stdin 到 EOF 会空转 96% 单核并每秒写 20MB 日志。
//    QProcess 默认的 stdin 是打开着的管道且我们从不写入 → 它一直阻塞在 read，
//    CPU 0%。一旦 closeWriteChannel() 或改用 startDetached，就会踩上面那个坑。
//
//  生命周期：程序退出时 QProcess 析构会终止 WinNFSd（干净）。
//    所以"要看板端录像/同步"时 PC 端程序要保持运行。
// ============================================================

#include <QObject>
#include <QString>

class QProcess;
class QTimer;

class NfsLauncher : public QObject
{
    Q_OBJECT
public:
    static NfsLauncher* instance();

    // 启动守护（非 Windows / 找不到 WinNFSd 时会自己禁用并记一条日志，不影响主流程）
    void start();

    bool    isServing() const;          // 当前是否有 NFS 在监听 2049
    QString lastError() const { return m_lastError; }

private slots:
    void ensureRunning();               // 定时自愈：进程没了就重起

private:
    explicit NfsLauncher(QObject* parent = nullptr);

    QString findExe() const;            // <exe>/../tools/nfs/WinNFSd.exe
    QString shareRoot() const;          // storage.nasLocal，反斜杠化
    QString lanIp() const;              // 本机 192.168.14.x，取不到就取第一个非回环 IPv4
    bool    portListening() const;      // 127.0.0.1:2049 已有服务（例如用户手动开过）

    QProcess* m_proc     = nullptr;
    QTimer*   m_watch    = nullptr;
    QString   m_lastError;
    bool      m_disabled = false;
};

#endif // NFSLAUNCHER_H
