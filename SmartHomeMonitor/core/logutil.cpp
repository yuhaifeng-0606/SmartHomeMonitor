#include "logutil.h"
#include "appcontext.h"
#include "data/mysqlite.h"

#include <QDateTime>
#include <QDebug>

LogUtil::LogUtil() {}

bool LogUtil::write(const QString& level, const QString& module, const QString& content)
{
    // 控制台同步输出（板端 tail / PC 调试都能看到）
    if (level == QLatin1String("ERROR"))
        qCritical().noquote() << "[" << module << "]" << content;
    else if (level == QLatin1String("WARN"))
        qWarning().noquote()  << "[" << module << "]" << content;
    else if (level == QLatin1String("DEBUG"))
        qDebug().noquote()    << "[" << module << "]" << content;
    else
        qInfo().noquote()     << "[" << module << "]" << content;

    // 写库（库不可用时静默失败，不影响主流程）
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen())
        return false;

    // 带当前登录用户，方便追溯"谁在什么时候做了什么"
    AppContext* ctx = AppContext::instance();
    const QString user = ctx && ctx->isLoggedIn() ? ctx->account() : QStringLiteral("(未登录)");
    const QString full = user + QStringLiteral(" | ") + content;
    const QString now  = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    const bool ok = db->exec(
        QStringLiteral("INSERT INTO t_log(level,module,content,create_time) VALUES(?,?,?,?)"),
        { level, module, full, now });
    if (!ok)
        qWarning() << "[LogUtil] 写日志失败:" << db->lastError();
    return ok;
}

bool LogUtil::debug(const QString& m, const QString& c) { return write("DEBUG", m, c); }
bool LogUtil::info (const QString& m, const QString& c) { return write("INFO",  m, c); }
bool LogUtil::warn (const QString& m, const QString& c) { return write("WARN",  m, c); }
bool LogUtil::error(const QString& m, const QString& c) { return write("ERROR", m, c); }
