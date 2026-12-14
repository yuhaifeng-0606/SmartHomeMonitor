#include "usermodel.h"
#include "data/mysqlite.h"
#include "core/md5util.h"
#include "core/logutil.h"

#include <QDateTime>

UserModel::UserModel() {}

UserInfo UserModel::verify(const QString& account, const QString& password)
{
    UserInfo u;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) {
        m_lastError = QStringLiteral("数据库未打开");
        return u;
    }

    const QString md5 = Md5Util::md5(password);
    const QueryResult r = db->query(
        QStringLiteral("SELECT u.id, u.account, u.name, u.role_id, r.code "
                       "FROM t_user u LEFT JOIN t_role r ON r.id = u.role_id "
                       "WHERE u.account=? AND u.password_md5=? AND u.status=1"),
        { account, md5 });

    if (!r.ok || r.rows.isEmpty()) {
        m_lastError = QStringLiteral("账号或密码错误");
        LogUtil::warn("登录", QStringLiteral("登录失败：账号=%1").arg(account));
        return u;
    }

    const QStringList& row = r.rows.first();
    u.id       = row.value(0).toInt();
    u.account  = row.value(1);
    u.name     = row.value(2);
    u.roleId   = row.value(3).toInt();
    u.roleCode = row.value(4);
    u.valid    = true;

    LogUtil::info("登录", QStringLiteral("登录成功：%1(%2)").arg(u.name).arg(u.roleCode));
    return u;
}

UserInfo UserModel::findByAccount(const QString& account)
{
    UserInfo u;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) {
        m_lastError = QStringLiteral("数据库未打开");
        return u;
    }

    const QueryResult r = db->query(
        QStringLiteral("SELECT u.id, u.account, u.name, u.role_id, r.code "
                       "FROM t_user u LEFT JOIN t_role r ON r.id = u.role_id "
                       "WHERE u.account=? AND u.status=1"),
        { account });

    if (!r.ok || r.rows.isEmpty()) {
        m_lastError = QStringLiteral("账号不存在或已禁用");
        return u;
    }

    const QStringList& row = r.rows.first();
    u.id       = row.value(0).toInt();
    u.account  = row.value(1);
    u.name     = row.value(2);
    u.roleId   = row.value(3).toInt();
    u.roleCode = row.value(4);
    u.valid    = true;

    LogUtil::info("登录", QStringLiteral("人脸登录成功：%1(%2)").arg(u.name).arg(u.roleCode));
    return u;
}

// ------------------------------------------------------------------
//  注册新账号
//  规则与二阶段 meetRec 对齐：账号 2~20 字符、不能含空格；密码至少 3 位。
//  角色固定为操作员(2)——管理员账号只能由管理员在后台维护，不开放自助注册。
// ------------------------------------------------------------------
int UserModel::add(const QString& account, const QString& password,
                   const QString& name, int roleId)
{
    const QString acc = account.trimmed();
    if (acc.size() < 2 || acc.size() > 20) {
        m_lastError = QStringLiteral("账号需 2~20 个字符");
        return -1;
    }
    if (acc.contains(QLatin1Char(' ')) || acc.contains(QLatin1Char('\t'))) {
        m_lastError = QStringLiteral("账号不能包含空格");
        return -1;
    }
    if (password.size() < 3) {
        m_lastError = QStringLiteral("密码至少 3 位");
        return -1;
    }

    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) {
        m_lastError = QStringLiteral("数据库未打开");
        return -1;
    }

    if (findByAccount(acc).valid) {
        m_lastError = QStringLiteral("账号已存在：%1").arg(acc);
        return -1;
    }

    const QString md5  = Md5Util::md5(password);
    const QString nick = name.trimmed().isEmpty() ? acc : name.trimmed();
    const QString now  = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    if (!db->exec(QStringLiteral("INSERT INTO t_user(account, password_md5, name, role_id, status, create_time) "
                                 "VALUES(?, ?, ?, ?, 1, ?)"),
                  { acc, md5, nick, roleId, now })) {
        m_lastError = QStringLiteral("写入失败：%1").arg(db->lastError());
        return -1;
    }

    LogUtil::info("登录", QStringLiteral("注册成功：%1（%2）").arg(acc).arg(nick));
    return int(db->lastInsertId());
}

// ------------------------------------------------------------------
//  同步用：口令已经是 md5（另一端注册后同步过来），幂等写入
//  已存在返回 0，不报错——避免两端互推时无限报"账号已存在"。
// ------------------------------------------------------------------
int UserModel::addMd5(const QString& account, const QString& md5,
                      const QString& name, int roleId)
{
    const QString acc = account.trimmed();
    if (acc.isEmpty() || md5.isEmpty())
        return 0;

    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) {
        m_lastError = QStringLiteral("数据库未打开");
        return -1;
    }

    if (findByAccount(acc).valid)
        return 0;                        // 幂等：已有就跳过

    const QString nick = name.trimmed().isEmpty() ? acc : name.trimmed();
    const QString now  = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    if (!db->exec(QStringLiteral("INSERT INTO t_user(account, password_md5, name, role_id, status, create_time) "
                                 "VALUES(?, ?, ?, ?, 1, ?)"),
                  { acc, md5, nick, roleId, now })) {
        m_lastError = QStringLiteral("同步写入失败：%1").arg(db->lastError());
        return -1;
    }

    LogUtil::info("登录", QStringLiteral("同步用户：%1（%2）").arg(acc).arg(nick));
    return int(db->lastInsertId());
}
