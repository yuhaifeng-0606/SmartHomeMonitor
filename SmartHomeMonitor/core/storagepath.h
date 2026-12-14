#ifndef STORAGEPATH_H
#define STORAGEPATH_H

// ============================================================
//  StoragePath —— 大文件落点的唯一出口（DESIGN §3.6）
//
//  ★ 设计原文（必须严格按这个方向，不要反过来）：
//        PC（Windows）把目录共享出去  →  板子把共享挂到 /mnt/nas
//        →  采集线程直接写 /mnt/nas/record/xxx.mkv（文件其实一直在 PC 上）
//
//    反过来（板子起 Samba/NFS 服务端、PC 去挂板子）是错的，三条理由见 DESIGN §3.6：
//      eMMC 写寿命（录一段视频要写两次闪存）、板子算力与磁盘调度抢 CPU、
//      PC 端"能列出、能删、不能播"。**本文件只实现正确方向。**
//
//  ★ 三级落点（自动降级，每级都写日志，答辩时能讲清当前用的是哪一级）：
//        1) NAS   /mnt/nas/record        挂载成功时（首选，一次都不落 eMMC）
//        2) USB   /media/usb0/record     没网/答辩现场没带笔记本时
//        3) LOCAL <exe目录>/record       最后兜底，写的是 eMMC，日志里会警告
//
//  ★ 为什么不用"写一个文件试试"来判断可用性：
//      NFS 服务端掉线时 access()/write() 会阻塞在内核里（hard 挂载），
//      GUI 线程一调就整个界面冻住。所以判断只用 **/proc/mounts 文本**，
//      真正的 IO 超时控制交给 mount 选项（soft,timeo=50,retrans=2，见 net/nas-mount.sh）。
//
//  ★ 配置（与 network.ini 同一个文件，[storage] 段）：
//        nasRoot   = /mnt/nas            板端挂载点（必须与 nas-mount.sh 一致）
//        nasLocal  = D:/Graduation_project/SmartHomeData    PC 端对应的本地路径（回放映射用）
//        usbRoot   = /media/usb0         留空则自动扫 /media/*
//        force     = none|nas|usb|local  调试/答辩演示强制某一级，默认 none
// ============================================================

#include <QString>
#include <QStringList>

namespace StoragePath {

// 一次探测的结果
struct Info
{
    QString kind;           // "nas" / "usb" / "local"
    QString kindLabel;      // "网络盘(NAS)" / "U 盘" / "本机(eMMC)"
    QString root;           // 落点根目录，如 /mnt/nas
    QString recordDir;      // <root>/record
    QString snapshotDir;    // <root>/snapshot
    QString detail;         // 一句话说明来源（写日志/给界面）
    bool    degraded = false;   // true = 没到 NAS（降级了），界面可以标黄
};

// ---- 读 ----
QString iniPath();                    // 与 NetConfig::iniPath() 同一个文件
QString nasRoot();                    // 默认 /mnt/nas
QString nasLocal();                   // 默认 D:/Graduation_project/SmartHomeData
QString usbRoot();                    // 默认 /media/usb0
QString forceKind();                  // 默认 none
QString recordDir();                  // 当前生效的录像根目录
QString snapshotDir();                // 当前生效的抓图根目录
Info    current();                    // 完整探测结果（内部缓存 10 秒）

// ---- 写 / 控制 ----
void invalidate();                    // 强制下次重探（U 盘插拔、NAS 上线后调）
bool ensureDirs();                    // 建好 record/snapshot 两级目录
void save(const QString& key, const QString& value);   // 写 [storage] 配置

// ---- PC 端回放用：把记录里的板端路径映射成本机能直接播的路径 ----
//    /mnt/nas/record/ch1_20261208_151230.mkv  →  D:/Graduation_project/SmartHomeData/record/ch1_...mkv
//    映射不上（不是 NAS 路径 / 没配 nasLocal）则**原样返回**，调用方按原路径播即可。
QString localize(const QString& recordedPath);
bool    isRemotePath(const QString& path);    // 是否以 nasRoot 开头

// ---- 自检（main --storage），返回 false 表示最关键的写测试失败 ----
bool    selfTest(QString* report);

} // namespace StoragePath

#endif // STORAGEPATH_H
