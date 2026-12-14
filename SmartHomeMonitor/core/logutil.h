#ifndef LOGUTIL_H
#define LOGUTIL_H

// ============================================================
//  LogUtil —— 分级日志统一入口（写 t_log + qDebug 同步输出）
//
//  为什么要统一入口：
//    方案要求"日志分级记录、关键节点可追溯"。各处自己拼 INSERT 字段含义会漂，
//    这里收成一个函数，写库 + 控制台同步，方便板端 tail 和事后查 t_log。
//
//  表结构（guide/schema.sql）：
//    t_log(id, level, module, content, create_time)
//
//  用法：
//    LogUtil::info ("监控", "通道1 开启画面 /dev/video0");
//    LogUtil::warn ("监控", "通道2 采集线程初始化失败: 打开设备失败");
//    LogUtil::error("系统", "数据库打开失败");
// ============================================================

#include <QString>

class LogUtil
{
public:
    // level: "DEBUG"/"INFO"/"WARN"/"ERROR"
    static bool debug(const QString& module, const QString& content);
    static bool info (const QString& module, const QString& content);
    static bool warn (const QString& module, const QString& content);
    static bool error(const QString& module, const QString& content);

    // 通用写入
    static bool write(const QString& level, const QString& module, const QString& content);

private:
    LogUtil();
};

#endif // LOGUTIL_H
