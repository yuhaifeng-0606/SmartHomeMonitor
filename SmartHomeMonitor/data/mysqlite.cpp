#include "mysqlite.h"

#include <sqlite3.h>
#include <QFile>
#include <QFileInfo>
#include <QDir>

MySqlite* MySqlite::m_instance = nullptr;

// ------------------------------------------------------------
// 单例
// ------------------------------------------------------------
MySqlite* MySqlite::getInstance(const QString& dbPath)
{
    if (m_instance == nullptr) {
        m_instance = new MySqlite();
        const QString path = dbPath.isEmpty() ? QStringLiteral("videodb.db") : dbPath;
        m_instance->open(path);
    }
    return m_instance;
}

void MySqlite::destroy()
{
    if (m_instance != nullptr) {
        delete m_instance;
        m_instance = nullptr;
    }
}

MySqlite::MySqlite() {}
MySqlite::~MySqlite()
{
    if (m_db != nullptr) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

// ------------------------------------------------------------
// 打开数据库
//   ★ 只负责"连上"，不负责"建表"。建表由 Navicat 执行 guide/schema.sql 完成。
//     连不上或文件不存在时，isOpen() 为 false，调用方（main.cpp 的启动自检）给提示。
// ------------------------------------------------------------
bool MySqlite::open(const QString& dbPath)
{
    m_dbPath = dbPath;

    int rc = sqlite3_open(dbPath.toUtf8().constData(), &m_db);
    if (rc != SQLITE_OK) {
        m_lastError = QStringLiteral("无法打开数据库 %1：%2")
                          .arg(dbPath, QString::fromUtf8(sqlite3_errmsg(m_db)));
        if (m_db != nullptr) { sqlite3_close(m_db); m_db = nullptr; }
        return false;
    }

    // 老版 sqlite3 在 Windows 上默认可能不认 UTF-8 中文路径/内容，显式设一次
    sqlite3_exec(m_db, "PRAGMA encoding='UTF-8';", nullptr, nullptr, nullptr);
    sqlite3_busy_timeout(m_db, 3000);   // 偶发占用时等 3 秒而不是立刻失败

    return true;
}

bool MySqlite::fileExists(const QString& dbPath)
{
    return QFileInfo::exists(dbPath);
}

// ------------------------------------------------------------
// 参数绑定：QString→TEXT  int→INTEGER  double→REAL  QByteArray→BLOB  空→NULL
// ------------------------------------------------------------
void MySqlite::bindValue(sqlite3_stmt* stmt, int index, const QVariant& v)
{
    switch (v.type()) {
    case QVariant::Int:
    case QVariant::UInt:
    case QVariant::LongLong:
    case QVariant::ULongLong:
    case QVariant::Bool:
        sqlite3_bind_int64(stmt, index, v.toLongLong());
        break;

    case QVariant::Double:
        sqlite3_bind_double(stmt, index, v.toDouble());
        break;

    case QVariant::ByteArray:
        // BLOB：人脸样本、缩略图走这条路
        {
            const QByteArray ba = v.toByteArray();
            sqlite3_bind_blob(stmt, index, ba.constData(), ba.size(), SQLITE_TRANSIENT);
        }
        break;

    default:
        if (v.isNull()) {
            sqlite3_bind_null(stmt, index);
        } else {
            const QByteArray utf8 = v.toString().toUtf8();
            sqlite3_bind_text(stmt, index, utf8.constData(), utf8.size(), SQLITE_TRANSIENT);
        }
        break;
    }
}

// ------------------------------------------------------------
// 把结果集填进 QueryResult（全部按 TEXT 取，整数由调用方 toInt）
// ------------------------------------------------------------
void MySqlite::fillResult(sqlite3_stmt* stmt, QueryResult& out)
{
    const int cols = sqlite3_column_count(stmt);
    out.headers.clear();
    for (int i = 0; i < cols; ++i) {
        out.headers << QString::fromUtf8(sqlite3_column_name(stmt, i));
    }

    out.rows.clear();
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        QStringList row;
        row.reserve(cols);
        for (int i = 0; i < cols; ++i) {
            if (sqlite3_column_type(stmt, i) == SQLITE_NULL) {
                row << QString();                       // NULL → 空串
            } else {
                const unsigned char* txt = sqlite3_column_text(stmt, i);
                row << (txt ? QString::fromUtf8(reinterpret_cast<const char*>(txt))
                            : QString());
            }
        }
        out.rows << row;
    }
}

// ------------------------------------------------------------
// exec：无返回集
// ------------------------------------------------------------
bool MySqlite::exec(const QString& sql, const QList<QVariant>& binds)
{
    if (m_db == nullptr) { m_lastError = QStringLiteral("数据库未打开"); return false; }

    sqlite3_stmt* stmt = nullptr;
    const QByteArray sqlUtf8 = sql.toUtf8();

    if (sqlite3_prepare_v2(m_db, sqlUtf8.constData(), sqlUtf8.size(), &stmt, nullptr) != SQLITE_OK) {
        m_lastError = QStringLiteral("SQL 编译失败：%1\nSQL: %2")
                          .arg(QString::fromUtf8(sqlite3_errmsg(m_db)), sql);
        return false;
    }

    for (int i = 0; i < binds.size(); ++i) {
        bindValue(stmt, i + 1, binds.at(i));
    }

    const int rc = sqlite3_step(stmt);
    const bool ok = (rc == SQLITE_DONE || rc == SQLITE_ROW);
    if (!ok) {
        m_lastError = QStringLiteral("SQL 执行失败：%1\nSQL: %2")
                          .arg(QString::fromUtf8(sqlite3_errmsg(m_db)), sql);
    }
    sqlite3_finalize(stmt);      // ★ 必须配对，否则内存泄漏
    return ok;
}

// ------------------------------------------------------------
// query：有返回集
// ------------------------------------------------------------
QueryResult MySqlite::query(const QString& sql, const QList<QVariant>& binds)
{
    QueryResult out;
    if (m_db == nullptr) { m_lastError = QStringLiteral("数据库未打开"); return out; }

    sqlite3_stmt* stmt = nullptr;
    const QByteArray sqlUtf8 = sql.toUtf8();

    if (sqlite3_prepare_v2(m_db, sqlUtf8.constData(), sqlUtf8.size(), &stmt, nullptr) != SQLITE_OK) {
        m_lastError = QStringLiteral("SQL 编译失败：%1\nSQL: %2")
                          .arg(QString::fromUtf8(sqlite3_errmsg(m_db)), sql);
        return out;
    }

    for (int i = 0; i < binds.size(); ++i) {
        bindValue(stmt, i + 1, binds.at(i));
    }

    fillResult(stmt, out);
    out.ok = true;

    sqlite3_finalize(stmt);
    return out;
}

int MySqlite::queryInt(const QString& sql, const QList<QVariant>& binds, int defaultValue)
{
    const QueryResult r = query(sql, binds);
    if (!r.ok || r.rows.isEmpty() || r.rows.first().isEmpty()) return defaultValue;
    bool ok = false;
    const int v = r.rows.first().first().toInt(&ok);
    return ok ? v : defaultValue;
}

QStringList MySqlite::queryColumn(const QString& sql, const QList<QVariant>& binds)
{
    QStringList out;
    const QueryResult r = query(sql, binds);
    for (const QStringList& row : r.rows) {
        if (!row.isEmpty()) out << row.first();
    }
    return out;
}

// ------------------------------------------------------------
// 事务
// ------------------------------------------------------------
bool MySqlite::begin()    { return exec(QStringLiteral("BEGIN TRANSACTION;")); }
bool MySqlite::commit()   { return exec(QStringLiteral("COMMIT;")); }
bool MySqlite::rollback() { return exec(QStringLiteral("ROLLBACK;")); }

qint64 MySqlite::lastInsertId() const
{
    return (m_db == nullptr) ? 0 : static_cast<qint64>(sqlite3_last_insert_rowid(m_db));
}
