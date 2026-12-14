#include "recordmodel.h"
#include "data/mysqlite.h"

#include <QSet>

QString RecordRow::sizeText() const
{
    if (size < 1024)            return QStringLiteral("%1 B").arg(size);
    if (size < 1024 * 1024)     return QStringLiteral("%1 KB").arg(size / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(size / 1024.0 / 1024.0, 0, 'f', 2);
}

RecordModel::RecordModel() {}

bool RecordModel::add(int channelNo, const QString& path,
                      const QString& startTime, const QString& endTime, int size)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    const bool ok = db->exec(
        QStringLiteral("INSERT INTO t_record(channel_no, path, start_time, end_time, size) "
                       "VALUES(?,?,?,?,?)"),
        { channelNo, path, startTime, endTime, size });
    if (!ok) m_lastError = db->lastError();
    return ok;
}

QList<RecordRow> RecordModel::list(int channelNo, int limit)
{
    QList<RecordRow> out;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return out;

    QString sql = QStringLiteral(
        "SELECT id, channel_no, path, start_time, end_time, size FROM t_record");
    QList<QVariant> binds;
    if (channelNo > 0) {
        sql += " WHERE channel_no=?";
        binds << channelNo;
    }
    sql += " ORDER BY id DESC";
    if (limit > 0) sql += QStringLiteral(" LIMIT %1").arg(limit);

    const QueryResult r = db->query(sql, binds);
    for (const QStringList& row : r.rows) {
        RecordRow rec;
        rec.id        = row.value(0).toInt();
        rec.channelNo = row.value(1).toInt();
        rec.path      = row.value(2);
        rec.startTime = row.value(3);
        rec.endTime   = row.value(4);
        rec.size      = row.value(5).toInt();
        out << rec;
    }
    return out;
}

bool RecordModel::remove(int id)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;
    const bool ok = db->exec(QStringLiteral("DELETE FROM t_record WHERE id=?"), { id });
    if (!ok) m_lastError = db->lastError();
    return ok;
}

int RecordModel::countRange(const QString& begin, const QString& end)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return 0;
    return db->queryInt(
        QStringLiteral("SELECT COUNT(*) FROM t_record WHERE start_time>=? AND start_time<?"),
        { begin, end }, 0);
}

QStringList RecordModel::removeRange(const QString& begin, const QString& end)
{
    QStringList paths;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return paths;

    // 先取路径，再删行（删完就查不到文件了）
    paths = db->queryColumn(
        QStringLiteral("SELECT path FROM t_record WHERE start_time>=? AND start_time<?"),
        { begin, end });
    if (paths.isEmpty()) return paths;

    const bool ok = db->exec(
        QStringLiteral("DELETE FROM t_record WHERE start_time>=? AND start_time<?"),
        { begin, end });
    if (!ok) {
        m_lastError = db->lastError();
        paths.clear();
    }
    return paths;
}

// ------------------------------------------------------------
//  远程同步三件套（板端导出 / PC 端导入）
// ------------------------------------------------------------

QList<RecordRow> RecordModel::querySince(int sinceId, int limit)
{
    QList<RecordRow> out;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return out;

    const QString sql = QStringLiteral(
        "SELECT id, channel_no, path, start_time, end_time, size "
        "FROM t_record WHERE id>? ORDER BY id ASC LIMIT %1")
        .arg(limit > 0 ? limit : 200);

    const QueryResult r = db->query(sql, { sinceId });
    for (const QStringList& row : r.rows) {
        RecordRow rec;
        rec.id        = row.value(0).toInt();
        rec.channelNo = row.value(1).toInt();
        rec.path      = row.value(2);
        rec.startTime = row.value(3);
        rec.endTime   = row.value(4);
        rec.size      = row.value(5).toInt();
        out << rec;
    }
    return out;
}

int RecordModel::maxId()
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return 0;
    return db->queryInt(QStringLiteral("SELECT COALESCE(MAX(id),0) FROM t_record"), {}, 0);
}

bool RecordModel::importRow(const RecordRow& r)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    const bool ok = db->exec(
        QStringLiteral("INSERT OR REPLACE INTO t_record"
                       "(id, channel_no, path, start_time, end_time, size) VALUES(?,?,?,?,?,?)"),
        { r.id, r.channelNo, r.path, r.startTime, r.endTime, r.size });
    if (!ok) m_lastError = db->lastError();
    return ok;
}

// ------------------------------------------------------------
//  全量对账：增量同步只增不减，板端删掉的记录客户端发现不了。
//  板端每次回 records 都附带 id 全集，客户端据此删掉自己多出来的行。
// ------------------------------------------------------------
QList<int> RecordModel::allIds()
{
    QList<int> out;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return out;

    const QStringList col = db->queryColumn(QStringLiteral("SELECT id FROM t_record"), {});
    out.reserve(col.size());
    for (const QString& s : col) {
        const int id = s.toInt();
        if (id > 0) out.append(id);
    }
    return out;
}

int RecordModel::removeNotIn(const QList<int>& keep)
{
    QSet<int> ks;
    for (int id : keep) ks.insert(id);

    int removed = 0;
    for (int id : allIds()) {
        if (ks.contains(id)) continue;
        // 只删 DB 行：文件在板端/共享目录，由板端删除，客户端不去动它
        if (remove(id)) ++removed;
    }
    return removed;
}
