#include "appcontext.h"
#include "core/global.h"

AppContext* AppContext::m_instance = nullptr;

AppContext::AppContext() {}

AppContext* AppContext::instance()
{
    if (m_instance == nullptr)
        m_instance = new AppContext();
    return m_instance;
}

void AppContext::destroy()
{
    delete m_instance;
    m_instance = nullptr;
}

// 按角色装载权限集合：
//   admin      → 全部导航 + 全部操作权限
//   operator   → 只读导航 + 只读操作
void AppContext::setSession(int userId, const QString& account,
                            const QString& userName, const QString& roleCode)
{
    m_userId   = userId;
    m_account  = account;
    m_userName = userName;
    m_roleCode = roleCode;
    m_privs.clear();

    // 所有导航页：admin 和 operator 都能看
    const QList<MenuItem> menus = Global::menuItems();
    for (const MenuItem& m : menus)
        m_privs.insert(m.privCode);

    // 操作权限
    m_privs.insert(Global::Priv::Playback);      // 回放（都允许）
    m_privs.insert(Global::Priv::Snapshot);      // 抓图（都允许）

    if (isAdmin()) {
        // admin：全部操作权限
        m_privs.insert(Global::Priv::ChannelOn);
        m_privs.insert(Global::Priv::Record);
        m_privs.insert(Global::Priv::AlarmHandle);
        m_privs.insert(Global::Priv::DeviceCtrl);
        m_privs.insert(Global::Priv::Arm);
        m_privs.insert(Global::Priv::Setting);
    }
}

void AppContext::clear()
{
    m_userId = 0;
    m_account.clear();
    m_userName.clear();
    m_roleCode.clear();
    m_privs.clear();
}

bool AppContext::hasAnyPriv(const QStringList& codes) const
{
    for (const QString& c : codes)
        if (m_privs.contains(c))
            return true;
    return false;
}

QString AppContext::debugString() const
{
    return QStringLiteral("user=%1(%2) role=%3 privs=%4")
        .arg(m_account).arg(m_userId).arg(m_roleCode).arg(m_privs.size());
}
