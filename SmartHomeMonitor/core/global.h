#ifndef GLOBAL_H
#define GLOBAL_H

// ============================================================
//  Global —— 智能家居监控终端的全局常量与配置
//
//  这里放：
//    1. 7 页菜单总表（界面顺序、权限 code、标题）
//    2. 启动自检用到的表名清单
//    3. 全局字符串常量（通道数、数据库名等）
//
//  菜单总表是唯一的：MainWin 建导航、AppContext 判权限，都从这里取，
//  不要各处硬编码。
// ============================================================

#include <QList>
#include <QString>
#include <QStringList>
#include <QCoreApplication>
#include <QDir>

// 一条导航项：权限 code 相同时才显示
struct MenuItem
{
    QString privCode;   // "menu.monitor"
    QString title;      // "实时监控"
    QString page;       // 对应页面标识（MainWin 内部路由用）
};

namespace Global {

// ---- 导航总表（顺序即左侧导航顺序）----
inline QList<MenuItem> menuItems()
{
    QList<MenuItem> list;
    list << MenuItem{ QStringLiteral("menu.dashboard"), QStringLiteral("主控"),        QStringLiteral("dashboard") }
         << MenuItem{ QStringLiteral("menu.monitor"),   QStringLiteral("实时监控"),    QStringLiteral("monitor") }
         << MenuItem{ QStringLiteral("menu.playback"),  QStringLiteral("录像回放"),    QStringLiteral("playback") }
         << MenuItem{ QStringLiteral("menu.alarm"),     QStringLiteral("报警查询"),    QStringLiteral("alarm") }
         << MenuItem{ QStringLiteral("menu.env"),       QStringLiteral("环境监测"),    QStringLiteral("env") }
         << MenuItem{ QStringLiteral("menu.voice"),     QStringLiteral("语音管家"),    QStringLiteral("voice") }
         << MenuItem{ QStringLiteral("menu.setting"),   QStringLiteral("系统设置"),    QStringLiteral("setting") };
    return list;
}

// ---- 权限 code（按钮 / 操作，业务层拦截用）----
namespace Priv {
    static const char* const ChannelOn     = "btn.channel.on";      // 开启/关闭画面
    static const char* const Record        = "btn.record";          // 手动录像
    static const char* const Snapshot      = "btn.snapshot";        // 抓图
    static const char* const Playback      = "btn.playback";        // 回放/导出
    static const char* const AlarmHandle   = "btn.alarm.handle";    // 报警处置
    static const char* const DeviceCtrl    = "btn.device.ctrl";     // 控制继电器/风扇/蜂鸣器
    static const char* const Arm           = "btn.arm";             // 布防/撤防
    static const char* const Setting       = "btn.setting";         // 改配置
}

// ---- 全局常量 ----
namespace Const {
    static const int MaxChannel = 4;                 // 最大监控通道数
    static const int MinIntervalMin = 1;             // 最小分片间隔(分钟)
    static const int LoginMaxFail = 5;               // 连续失败锁定次数
}

// ---- 数据库 ----
// ★ 必须给绝对路径（2026-12-08 修）：
//   sqlite3_open("smarthome.db") 是相对**进程当前目录**的。板端由 systemd
//   启动，cwd 是 /root 而不是 bin/，于是服务把库建在 /root/smarthome.db，
//   而手动跑 --storage / --recordtest 时命中的又是 bin/smarthome.db ——
//   同一台机器上出现两个库，界面"刚录的录像不见了"就是这么来的。
inline QString dbFileName()
{
    static QString cached;
    if (cached.isEmpty()) {
        QString d = QCoreApplication::applicationDirPath();
        if (d.isEmpty())
            d = QDir::currentPath();
        cached = QDir::cleanPath(d + QStringLiteral("/smarthome.db"));
    }
    return cached;
}

// ---- 本项目要求的全部表名（与 guide/schema.sql 一一对应）----
inline QStringList requiredTables()
{
    return QStringList()
        << QStringLiteral("t_user")
        << QStringLiteral("t_role")
        << QStringLiteral("t_monitor_channel")
        << QStringLiteral("t_device")
        << QStringLiteral("t_sensor_data")
        << QStringLiteral("t_alarm")
        << QStringLiteral("t_record")
        << QStringLiteral("t_linkage_rule")
        << QStringLiteral("t_setting")
        << QStringLiteral("t_ai_memory")
        << QStringLiteral("t_face")
        << QStringLiteral("t_log");
}

// ---- 关键表（这些表没数据界面会空，启动自检要看）----
inline QStringList keyTables()
{
    return QStringList()
        << QStringLiteral("t_user")
        << QStringLiteral("t_role")
        << QStringLiteral("t_monitor_channel");
}

} // namespace Global

#endif // GLOBAL_H
