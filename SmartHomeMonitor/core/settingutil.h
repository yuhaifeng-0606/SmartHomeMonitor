#ifndef SETTINGUTIL_H
#define SETTINGUTIL_H

// ============================================================
//  SettingUtil —— t_setting 键值配置读写（单例 + 内存缓存）
//
//  为什么要缓存：布防判定、移动侦测灵敏度这类参数**每帧/每秒都要读**，
//  每次都查库会把 GUI 线程拖慢。所以启动时全量读进 QMap，读走内存，
//  写的时候同时更新库和缓存。
//
//  已定义的配置键（见 guide/schema.sql 的种子数据）：
//      video.dir           录像根目录
//      photo.dir           抓图根目录
//      export.dir          导出根目录
//      record.slice.minute 自动录像分段分钟数
//      record.auto         通道开启后是否自动录像
//      face.threshold      LBPH 距离阈值（越小越严格，默认 60）
//      face.sample.total   人脸采集张数
//      motion.area.ratio   移动侦测触发面积占比
//      arm.enable          布防总开关
//      arm.time.begin/end  布防起止时间
//      alarm.smoke.v       烟雾报警阈值（V，默认 1.80，高于触发）
//      alarm.flame.v       火焰报警阈值（V，默认 1.50，低于触发）
//      alarm.rain.v        雨滴报警阈值（V，默认 1.50，低于触发）
//      alarm.buzzer.enable 报警联动是否响蜂鸣器（1/0）
//      alarm.relay.enable  报警联动是否给继电器1 2 秒脉冲（1/0，默认关）
//      demo.mode           一键演示模式
//      door.auto.close     开门后自动复位秒数
//      identify.enable     识别总开关
//      menu.hidden         自定义菜单：被隐藏的菜单 code，逗号分隔
//
//  用法：
//      const double th = SettingUtil::getDouble("face.threshold", 60.0);
//      SettingUtil::set("face.threshold", "45");
//      const QStringList hidden = SettingUtil::getList("menu.hidden");
// ============================================================

#include <QString>
#include <QStringList>
#include <QMap>

class SettingUtil
{
public:
    // ---- 读（不会失败，取不到就返回默认值）----
    static QString     get(const QString& key, const QString& def = QString());
    static int         getInt(const QString& key, int def = 0);
    static double      getDouble(const QString& key, double def = 0.0);
    static bool        getBool(const QString& key, bool def = false);
    // 逗号分隔的键（如 menu.hidden → {"menu.visitor","menu.image"}）
    static QStringList getList(const QString& key);

    // ---- 写（同时更新数据库与缓存）----
    static bool set(const QString& key, const QString& value);

    // ---- ★ 存储路径的默认值（甲 2026-10-13）----
    //   为什么要有这个：录像/抓图的存储地址原来是"空的"，运行期会回退到
    //   QDir::currentPath()（从 bin 启动就落到 bin 根，几十个监控文件混在 exe 和 DLL 里），
    //   而抓图默认值又是硬编码的 E:/SecPlatformData/photo（很多机器没有 E 盘）。
    //   现在统一：以 **exe 所在目录** 为基准派生，落到 bin 下的固定子目录。
    //     基准  : dataDir()          = <exe目录>
    //     录像  : videoDir()         = <exe目录>/record
    //     抓图  : photoDir()         = <exe目录>/photo
    //     导出  : exportDir()        = <exe目录>/export
    //   一律用正斜杠，避免路径里混 '\' 和 '/'（FFmpeg/OpenCV 都吃正斜杠）。
    static QString dataDir();     // 默认数据根目录（exe 所在目录）
    static QString videoDir();    // 默认录像目录
    static QString photoDir();    // 默认抓图目录
    static QString exportDir();   // 默认导出目录

    // 从数据库重新全量装载（改库之后调用；一般用不上，set() 已经同步了）
    static void reload();

    // 清掉缓存，下次读时重新装载（关闭程序或切库时用）
    static void clearCache();

private:
    SettingUtil();
    static void ensureLoaded();

    static QMap<QString, QString> m_cache;
    static bool m_loaded;
};

#endif // SETTINGUTIL_H
