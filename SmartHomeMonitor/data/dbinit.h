#ifndef DBINIT_H
#define DBINIT_H

// ============================================================
//  DbInit —— 数据库启动自检
//
//  建库方式：guide/schema.sql 是表结构唯一来源，用 sqlite3 CLI 或 Navicat
//  执行一遍得到 smarthome.db。程序里不写 CREATE TABLE（避免两处表结构漂移）。
//
//  本类启动时做"体检"：库在不在、能不能开、表齐不齐、关键表有没有种子数据。
//  缺表就明确告诉用户"去跑 schema.sql"，而不是等界面崩了才发现。
// ============================================================

#include <QString>
#include <QStringList>
#include <QList>
#include <QPair>

class DbInit
{
public:
    struct Report {
        bool        dbExists   = false;
        bool        dbOpenable = false;
        bool        allOk      = false;
        QString     errorText;
        QStringList existingTables;
        QStringList missingTables;
        QList<QPair<QString, int>> rowCounts;

        QString summary() const;
        QString detail() const;
    };

    // 执行体检。dbPath 为空则用 smarthome.db
    static Report check(const QString& dbPath = QString());

    // 在 exe 目录及上级目录找"真的有业务表"的库文件
    static QString findDatabase(const QString& exeDir);

private:
    DbInit();
};

#endif // DBINIT_H
