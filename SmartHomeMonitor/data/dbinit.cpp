#include "dbinit.h"
#include "core/global.h"
#include "data/mysqlite.h"

#include <QDir>
#include <QFileInfo>
#include <QDebug>

DbInit::DbInit() {}

DbInit::Report DbInit::check(const QString& dbPath)
{
    Report rep;
    const QString path = dbPath.isEmpty() ? Global::dbFileName() : dbPath;

    rep.dbExists = QFileInfo::exists(path);
    if (!rep.dbExists) {
        rep.errorText = QStringLiteral("数据库文件不存在：%1（请执行 guide/schema.sql 建库）").arg(path);
        return rep;
    }

    MySqlite* db = MySqlite::getInstance(path);
    rep.dbOpenable = db->isOpen();
    if (!rep.dbOpenable) {
        rep.errorText = QStringLiteral("数据库打不开：%1").arg(db->lastError());
        return rep;
    }

    // 现有表
    const QString sql = QStringLiteral(
        "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'");
    rep.existingTables = db->queryColumn(sql);

    // 缺哪些表
    for (const QString& t : Global::requiredTables())
        if (!rep.existingTables.contains(t))
            rep.missingTables << t;

    // 关键表行数
    for (const QString& t : Global::keyTables()) {
        int n = db->queryInt(
            QStringLiteral("SELECT COUNT(*) FROM %1").arg(t), {}, 0);
        rep.rowCounts << qMakePair(t, n);
    }

    rep.allOk = rep.missingTables.isEmpty();
    if (!rep.allOk)
        rep.errorText = QStringLiteral("缺少表：%1").arg(rep.missingTables.join(", "));
    return rep;
}

QString DbInit::Report::summary() const
{
    if (!dbExists)      return QStringLiteral("✗ 缺数据库：") + errorText;
    if (!dbOpenable)    return QStringLiteral("✗ 打不开：") + errorText;
    if (!allOk)         return QStringLiteral("✗ 缺表：") + missingTables.join(", ");
    return QStringLiteral("✓ 数据库正常（%1 张表）").arg(existingTables.size());
}

QString DbInit::Report::detail() const
{
    QStringList lines;
    lines << summary();
    for (const auto& p : rowCounts)
        lines << QStringLiteral("  表 %1 = %2 行").arg(p.first).arg(p.second);
    return lines.join('\n');
}

QString DbInit::findDatabase(const QString& exeDir)
{
    const QStringList cands = {
        exeDir + "/smarthome.db",
        exeDir + "/../smarthome.db",
        exeDir + "/../../smarthome.db",
    };
    for (const QString& c : cands) {
        if (QFileInfo::exists(c)) {
            // 判据是"有没有业务表"，不是"文件存不存在"
            MySqlite* db = MySqlite::getInstance(c);
            if (db->isOpen() && !db->queryColumn(
                    "SELECT name FROM sqlite_master WHERE type='table' AND name='t_user'").isEmpty())
                return c;
        }
    }
    return exeDir + "/smarthome.db";
}
