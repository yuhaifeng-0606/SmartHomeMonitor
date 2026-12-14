#ifndef USERMODEL_H
#define USERMODEL_H

// ============================================================
//  UserModel —— 用户登录验证（model 层）
// ============================================================

#include <QString>

struct UserInfo
{
    int     id       = 0;
    QString account;
    QString name;
    int     roleId   = 0;
    QString roleCode;
    bool    valid    = false;
};

class UserModel
{
public:
    UserModel();

    // 校验账号口令（明文 → md5 → 比对），成功返回有效 UserInfo
    UserInfo verify(const QString& account, const QString& password);

    // 按账号查找用户（人脸登录用，只查 status=1 的有效账号，不校验口令）
    UserInfo findByAccount(const QString& account);

    // 注册新账号（默认 roleId=2 操作员；管理员只能由管理员建，不开放自助注册）
    // 成功返回新用户 id，失败返回 -1 并置 lastError
    int add(const QString& account, const QString& password,
            const QString& name, int roleId = 2);

    // 同步用：口令已经是 md5（另一端传来），幂等——已存在返回 0，不报错
    int addMd5(const QString& account, const QString& md5,
               const QString& name, int roleId = 2);

    QString lastError() const { return m_lastError; }

private:
    QString m_lastError;
};

#endif // USERMODEL_H
