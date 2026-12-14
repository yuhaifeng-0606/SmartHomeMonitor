#include "alarmmodel.h"
#include "data/mysqlite.h"
#include "core/appcontext.h"
#include "core/logutil.h"

#include <QDateTime>
#include <QMap>

namespace {
QString typeText(const QString& t)
{
    static QMap<QString, QString> m = {
        { "motion",     QStringLiteral("移动侦测") },
        { "smoke",      QStringLiteral("烟雾报警") },
        { "fire",       QStringLiteral("火焰报警") },
        { "pir",        QStringLiteral("人体检测") },
        { "rain",       QStringLiteral("雨滴/漏水") },
        { "sound",      QStringLiteral("声音异常") },
        { "distance",   QStringLiteral("距离越界") },
        { "device_off", QStringLiteral("设备离线") },
    };
    return m.value(t, t);
}

QString statusText(int s)
{
    switch (s) {
    case 0: return QStringLiteral("未处理");
    case 1: return QStringLiteral("处理中");
    case 2: return QStringLiteral("已处理");
    case 3: return QStringLiteral("误报");
    default: return QStringLiteral("未知");
    }
}
}

QString AlarmRow::typeText() const   { return ::typeText(type); }
QString AlarmRow::statusText() const { return ::statusText(status); }

AlarmModel::AlarmModel() {}

int AlarmModel::add(const QString& type, int deviceId, int channelId, const QString& detail)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return 0;

    const QString now = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const bool ok = db->exec(
        QStringLiteral("INSERT INTO t_alarm(type, device_id, channel_id, detail, status, create_time) "
                       "VALUES(?,?,?,?,0,?)"),
        { type, deviceId, channelId, detail, now });
    if (!ok) {
        m_lastError = db->lastError();
        return 0;
    }
    LogUtil::warn("报警", QStringLiteral("%1: %2").arg(typeText(type)).arg(detail));
    return (int)db->lastInsertId();
}

QList<AlarmRow> AlarmModel::query(const QString& type, int status, int limit)
{
    QList<AlarmRow> out;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return out;

    QString sql = QStringLiteral(
        "SELECT id, type, device_id, channel_id, detail, status, handle_by, handle_time, create_time "
        "FROM t_alarm");
    QStringList cond;
    QList<QVariant> binds;

    if (!type.isEmpty()) { cond << "type=?";      binds << type; }
    if (status >= 0)     { cond << "status=?";    binds << status; }
    if (!cond.isEmpty())  sql += " WHERE " + cond.join(" AND ");
    sql += " ORDER BY id DESC";
    if (limit > 0) sql += QStringLiteral(" LIMIT %1").arg(limit);

    const QueryResult r = db->query(sql, binds);
    for (const QStringList& row : r.rows) {
        AlarmRow a;
        a.id         = row.value(0).toInt();
        a.type       = row.value(1);
        a.deviceId   = row.value(2).toInt();
        a.channelId  = row.value(3).toInt();
        a.detail     = row.value(4);
        a.status     = row.value(5).toInt();
        a.handleBy   = row.value(6);
        a.handleTime = row.value(7);
        a.createTime = row.value(8);
        out << a;
    }
    return out;
}

bool AlarmModel::handle(int id, int status, const QString& remark)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    const QString by  = AppContext::instance()->userName();
    const QString now = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const bool ok = db->exec(
        QStringLiteral("UPDATE t_alarm SET status=?, handle_by=?, handle_time=? WHERE id=?"),
        { status, by, now, id });
    if (!ok) m_lastError = db->lastError();
    else LogUtil::info("报警", QStringLiteral("处置报警#%1 → %2").arg(id).arg(statusText(status)));
    return ok;
}

int AlarmModel::count(const QString& type, int status)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return 0;

    QString sql = QStringLiteral("SELECT COUNT(*) FROM t_alarm");
    QStringList cond;
    QList<QVariant> binds;
    if (!type.isEmpty()) { cond << "type=?";   binds << type; }
    if (status >= 0)     { cond << "status=?"; binds << status; }
    if (!cond.isEmpty())  sql += " WHERE " + cond.join(" AND ");
    return db->queryInt(sql, binds, 0);
}

bool AlarmModel::remove(int id)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;
    const bool ok = db->exec(QStringLiteral("DELETE FROM t_alarm WHERE id=?"), { id });
    if (!ok) m_lastError = db->lastError();
    else LogUtil::info("报警", QStringLiteral("删除报警#%1").arg(id));
    return ok;
}

int AlarmModel::countRange(const QString& begin, const QString& end)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return 0;
    return db->queryInt(
        QStringLiteral("SELECT COUNT(*) FROM t_alarm WHERE create_time>=? AND create_time<?"),
        { begin, end }, 0);
}

int AlarmModel::removeRange(const QString& begin, const QString& end)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return -1;

    const int n = countRange(begin, end);
    if (n <= 0) return 0;

    const bool ok = db->exec(
        QStringLiteral("DELETE FROM t_alarm WHERE create_time>=? AND create_time<?"),
        { begin, end });
    if (!ok) {
        m_lastError = db->lastError();
        LogUtil::warn("报警", QStringLiteral("按时段删除失败：%1").arg(m_lastError));
        return -1;
    }
    LogUtil::info("报警", QStringLiteral("按时段删除报警 %1 条（%2 ~ %3）")
                            .arg(n).arg(begin).arg(end));
    return n;
}

// ------------------------------------------------------------
//  远程同步三件套（板端导出 / PC 端导入）
// ------------------------------------------------------------

QList<AlarmRow> AlarmModel::querySince(int sinceId, int limit)
{
    QList<AlarmRow> out;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return out;

    // 按 id 升序：客户端保留 maxId 继续往下问，漏一条就永远补不回来
    const QString sql = QStringLiteral(
        "SELECT id, type, device_id, channel_id, detail, status, handle_by, handle_time, create_time "
        "FROM t_alarm WHERE id>? ORDER BY id ASC LIMIT %1")
        .arg(limit > 0 ? limit : 200);

    const QueryResult r = db->query(sql, { sinceId });
    for (const QStringList& row : r.rows) {
        AlarmRow a;
        a.id         = row.value(0).toInt();
        a.type       = row.value(1);
        a.deviceId   = row.value(2).toInt();
        a.channelId  = row.value(3).toInt();
        a.detail     = row.value(4);
        a.status     = row.value(5).toInt();
        a.handleBy   = row.value(6);
        a.handleTime = row.value(7);
        a.createTime = row.value(8);
        out << a;
    }
    return out;
}

int AlarmModel::maxId()
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return 0;
    return db->queryInt(QStringLiteral("SELECT COALESCE(MAX(id),0) FROM t_alarm"), {}, 0);
}

bool AlarmModel::importRow(const AlarmRow& a)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    // OR REPLACE：板端改了处置状态（status/handle_by）也能刷新过来，
    // 否则 PC 端会一直显示"未处理"。主键 id 直接指定，不用自增。
    const bool ok = db->exec(
        QStringLiteral("INSERT OR REPLACE INTO t_alarm"
                       "(id, type, device_id, channel_id, detail, status, handle_by, handle_time, create_time) "
                       "VALUES(?,?,?,?,?,?,?,?,?)"),
        { a.id, a.type, a.deviceId, a.channelId, a.detail,
          a.status, a.handleBy, a.handleTime, a.createTime });
    if (!ok) m_lastError = db->lastError();
    return ok;
}

