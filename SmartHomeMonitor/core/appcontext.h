#ifndef APPCONTEXT_H
#define APPCONTEXT_H

// ============================================================
//  AppContext —— 全局会话上下文（单例）
//
//  管两样东西：
//    1. 当前登录用户（id / 账号 / 姓名 / 角色）
//    2. 当前用户的权限集合（admin 全量，operator 只读）
//
//  ★ 权限判定两层（答辩会问）：
//     界面层：导航/按钮灰不灰（管体验）
//     业务层：业务函数里再 hasPriv() 判一次（管安全）
//    只藏按钮不是安全措施。
//
//  角色约定（见 guide/schema.sql 种子数据）：
//     admin    管理员：全部权限
//     operator 操作员：只读（可看监控/环境/回放/报警，不能改配置/控制设备）
// ============================================================

#include <QString>
#include <QSet>

class AppContext
{
public:
    static AppContext* instance();
    static void destroy();

    // 登录成功后调用：记录用户信息并按角色装载权限集合
    void setSession(int userId, const QString& account,
                    const QString& userName, const QString& roleCode);
    void clear();

    bool isLoggedIn() const { return m_userId > 0; }

    int     userId()   const { return m_userId; }
    QString account()  const { return m_account; }
    QString userName() const { return m_userName; }
    QString roleCode() const { return m_roleCode; }
    bool    isAdmin()  const { return m_roleCode == QLatin1String("admin"); }

    // 业务层拦截用。code 形如 "menu.monitor" / "btn.channel.on"
    bool hasPriv(const QString& code) const { return m_privs.contains(code); }
    bool hasAnyPriv(const QStringList& codes) const;
    const QSet<QString>& privileges() const { return m_privs; }

    QString debugString() const;

private:
    AppContext();
    AppContext(const AppContext&) = delete;
    AppContext& operator=(const AppContext&) = delete;

    static AppContext* m_instance;

    int     m_userId = 0;
    QString m_account;
    QString m_userName;
    QString m_roleCode;
    QSet<QString> m_privs;
};

#endif // APPCONTEXT_H
