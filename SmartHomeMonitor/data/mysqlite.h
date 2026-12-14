#ifndef MYSQLITE_H
#define MYSQLITE_H

// ============================================================
//  MySqlite —— SQLite3 原生 C API 的统一封装（单例）
//
//  分层铁律：本类是 data 层，**只做通用 SQL 执行，不认识任何业务表名**。
//  业务表名只出现在 model/ 层。所以这里的方法都是"给一条 SQL、给一组参数"。
//
//  线程约定（重要）：
//      SQLite 句柄只在 GUI 线程使用。后台线程（解码/识别）必须用信号把结果
//      丢回 GUI 线程再落库。理由见方案 §8.2：自带的老版 sqlite3 在多线程
//      并发写同一个句柄时有崩溃风险，代价只是几毫秒排队，换来零锁竞争。
//
//  用法示例：
//      MySqlite* db = MySqlite::getInstance("videodb.db");
//      // 1) 无返回集
//      db->exec("UPDATE t_channel SET enable=1 WHERE id=?", {1});
//      // 2) 有返回集
//      QueryResult r = db->query("SELECT id,name FROM t_resident WHERE building_id=?", {2});
//      for (const QStringList& row : r.rows) { ... }
// ============================================================

#include <QString>
#include <QStringList>
#include <QList>
#include <QVariant>
#include <QDebug>

struct sqlite3;   // 前置声明，头文件里不暴露 sqlite3.h（避免依赖泄漏）

// 查询结果集：headers 是列名，rows 是数据行（全部按 TEXT 取，需要整数自己 toInt）
struct QueryResult {
    QStringList        headers;
    QList<QStringList> rows;
    bool ok = false;

    int  rowCount() const { return rows.size(); }
    bool isEmpty()  const { return rows.isEmpty(); }

    // 便捷取第一行第一列（常用于 COUNT(*)）
    QString first() const {
        return (rows.isEmpty() || rows.first().isEmpty()) ? QString() : rows.first().first();
    }
    int firstInt() const { return first().toInt(); }
};

class MySqlite
{
public:
    // 单例：首次调用时打开库。dbPath 为空则默认 "videodb.db"（与 exe 同级）
    static MySqlite* getInstance(const QString& dbPath = QString());
    static void destroy();

    // ---- 执行：无返回集（DDL / INSERT / UPDATE / DELETE） ----
    // binds 顺序对应 SQL 里的第 1、2、3 个 '?'
    bool exec(const QString& sql, const QList<QVariant>& binds = QList<QVariant>());

    // ---- 查询：有返回集 ----
    QueryResult query(const QString& sql,
                      const QList<QVariant>& binds = QList<QVariant>());

    // ---- 便捷查询：只要一个整数（COUNT(*) 之类） ----
    int queryInt(const QString& sql,
                 const QList<QVariant>& binds = QList<QVariant>(),
                 int defaultValue = 0);

    // ---- 便捷查询：只要第一列，返回字符串列表 ----
    QStringList queryColumn(const QString& sql,
                            const QList<QVariant>& binds = QList<QVariant>());

    // ---- 事务：三条一组使用 ----
    bool begin();
    bool commit();
    bool rollback();

    // ---- 最近一次 INSERT 产生的自增主键 ----
    qint64 lastInsertId() const;

    // ---- 最近一次错误信息（排查字段名写错、表不存在最有用） ----
    QString lastError() const { return m_lastError; }

    // ---- 库文件是否存在（启动自检用） ----
    static bool fileExists(const QString& dbPath);

    bool isOpen() const { return m_db != nullptr; }
    QString dbPath() const { return m_dbPath; }

private:
    MySqlite();
    ~MySqlite();
    MySqlite(const MySqlite&) = delete;
    MySqlite& operator=(const MySqlite&) = delete;

    bool open(const QString& dbPath);

    // 把 QVariant 按类型绑到第 index 个参数上（1 起）
    void bindValue(struct sqlite3_stmt* stmt, int index, const QVariant& v);

    // 把一条结果集的列名+数据填进 QueryResult
    void fillResult(struct sqlite3_stmt* stmt, QueryResult& out);

    static MySqlite* m_instance;

    struct sqlite3* m_db = nullptr;
    QString        m_dbPath;
    QString        m_lastError;
};

#endif // MYSQLITE_H
