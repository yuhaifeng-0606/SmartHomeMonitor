#include "settingutil.h"
#include "core/storagepath.h"      // 录像/抓图默认目录走 §3.6 的三级落点
#include "data/mysqlite.h"

#include <QDebug>
#include <QCoreApplication>
#include <QDir>

QMap<QString, QString> SettingUtil::m_cache;
bool SettingUtil::m_loaded = false;

SettingUtil::SettingUtil() {}

// ★ 存储路径默认值（甲 2026-10-13；§3.6 改造 2026-12-08）
//   基准曾经是 exe 所在目录，现在改由 StoragePath 统一决定，因为板端的大文件
//   必须落到 PC（/mnt/nas），不能写 eMMC。三级顺序：NAS → U 盘 → 本机。
//   这里是"没配置过时"的默认值，界面上填了具体目录仍然以界面为准。
QString SettingUtil::dataDir()
{
    QString d = QCoreApplication::applicationDirPath();
    if (d.isEmpty()) d = QDir::currentPath();
    return QDir::cleanPath(d).replace(QLatin1Char('\\'), QLatin1Char('/'));
}

QString SettingUtil::videoDir()  { return StoragePath::recordDir();   }
QString SettingUtil::photoDir()  { return StoragePath::snapshotDir(); }
QString SettingUtil::exportDir() { return dataDir() + QStringLiteral("/export"); }

// ------------------------------------------------------------
// 首次访问时全量装载
// ------------------------------------------------------------
void SettingUtil::ensureLoaded()
{
    if (m_loaded) return;
    m_loaded = true;          // 先置位，避免装载过程中递归又进来

    MySqlite* db = MySqlite::getInstance();
    const QueryResult r = db->query(QStringLiteral("SELECT key, value FROM t_setting;"));
    if (!r.ok) {
        qWarning() << "[SettingUtil] 读取 t_setting 失败:" << db->lastError();
        return;
    }
    for (const QStringList& row : r.rows) {
        if (row.size() >= 2) m_cache.insert(row.at(0), row.at(1));
    }
    qDebug().noquote() << QStringLiteral("[SettingUtil] 装载 %1 项配置").arg(m_cache.size());
}

// ------------------------------------------------------------
// 读
// ------------------------------------------------------------
QString SettingUtil::get(const QString& key, const QString& def)
{
    ensureLoaded();
    const QMap<QString, QString>::const_iterator it = m_cache.constFind(key);
    if (it == m_cache.constEnd()) return def;
    const QString v = it.value();
    return v.isEmpty() ? def : v;      // 空串也当"没配"，返回默认值
}

int SettingUtil::getInt(const QString& key, int def)
{
    const QString v = get(key);
    if (v.isEmpty()) return def;
    bool ok = false;
    const int n = v.toInt(&ok);
    return ok ? n : def;
}

double SettingUtil::getDouble(const QString& key, double def)
{
    const QString v = get(key);
    if (v.isEmpty()) return def;
    bool ok = false;
    const double d = v.toDouble(&ok);
    return ok ? d : def;
}

bool SettingUtil::getBool(const QString& key, bool def)
{
    const QString v = get(key);
    if (v.isEmpty()) return def;
    // 兼容 "1"/"0" 和 "true"/"false"
    return (v == QLatin1String("1") || v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
}

QStringList SettingUtil::getList(const QString& key)
{
    QStringList out;
    const QString v = get(key);
    if (v.isEmpty()) return out;
    const QStringList parts = v.split(QLatin1Char(','), QString::SkipEmptyParts);
    for (const QString& p : parts) {
        const QString t = p.trimmed();
        if (!t.isEmpty()) out << t;
    }
    return out;
}

// ------------------------------------------------------------
// 写：先写库，成功再更新缓存（写库失败就不动缓存，避免"界面变了库里没变"）
// ------------------------------------------------------------
bool SettingUtil::set(const QString& key, const QString& value)
{
    ensureLoaded();

    MySqlite* db = MySqlite::getInstance();
    const int n = db->queryInt(QStringLiteral("SELECT COUNT(*) FROM t_setting WHERE key=?"), { key });

    bool ok = false;
    if (n > 0) {
        ok = db->exec(QStringLiteral("UPDATE t_setting SET value=? WHERE key=?"), { value, key });
    } else {
        ok = db->exec(QStringLiteral("INSERT INTO t_setting(key,value) VALUES(?,?)"), { key, value });
    }

    if (ok) {
        m_cache.insert(key, value);
    } else {
        qWarning() << "[SettingUtil] 写入失败:" << key << db->lastError();
    }
    return ok;
}

void SettingUtil::reload()
{
    m_loaded = false;
    m_cache.clear();
    ensureLoaded();
}

void SettingUtil::clearCache()
{
    m_cache.clear();
    m_loaded = false;
}
