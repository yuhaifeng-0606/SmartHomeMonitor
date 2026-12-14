#include "monitorchannelmodel.h"
#include "data/mysqlite.h"
#include "core/logutil.h"

#include <QDebug>

MonitorChannelModel::MonitorChannelModel() {}

bool MonitorChannelModel::findByChannelNo(int channelNo, MonitorChannelInfo* out) const
{
    if (!out) return false;
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) {
        m_lastError = QStringLiteral("数据库未打开");
        return false;
    }

    const QueryResult r = db->query(
        QStringLiteral("SELECT id, channel_no, source_type, camera_name, video_dir, "
                       "image_dir, interval_min, enable FROM t_monitor_channel WHERE channel_no=?"),
        { channelNo });

    if (!r.ok || r.rows.isEmpty()) {
        m_lastError = db->lastError();
        return false;
    }

    const QStringList& row = r.rows.first();
    out->id          = row.value(0).toInt();
    out->channelNo   = row.value(1).toInt();
    out->sourceType  = row.value(2);
    out->cameraName  = row.value(3);
    out->videoDir    = row.value(4);
    out->imageDir    = row.value(5);
    out->intervalMin = row.value(6).toInt();
    out->enabled     = row.value(7).toInt() == 1;
    return true;
}

QList<MonitorChannelInfo> MonitorChannelModel::listAll() const
{
    QList<MonitorChannelInfo> list;
    for (int no = 1; no <= channelCount(); ++no) {
        MonitorChannelInfo info;
        if (findByChannelNo(no, &info)) {
            list << info;
        } else {
            info.channelNo = no;
            list << info;
        }
    }
    return list;
}

bool MonitorChannelModel::ensureRow(int channelNo, int* outId)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    MonitorChannelInfo info;
    if (findByChannelNo(channelNo, &info)) {
        if (outId) *outId = info.id;
        return true;
    }

    const bool ok = db->exec(
        QStringLiteral("INSERT INTO t_monitor_channel(channel_no, source_type, interval_min, enable) "
                       "VALUES(?,?,1,0)"),
        { channelNo, QStringLiteral("local") });
    if (!ok) {
        m_lastError = db->lastError();
        return false;
    }
    if (outId) *outId = (int)db->lastInsertId();
    return true;
}

bool MonitorChannelModel::saveChannel(int channelNo, const QString& sourceType,
                                      const QString& cameraName, const QString& videoDir,
                                      const QString& imageDir, int intervalMin)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    int id = 0;
    if (!ensureRow(channelNo, &id)) return false;

    const bool ok = db->exec(
        QStringLiteral("UPDATE t_monitor_channel SET source_type=?, camera_name=?, "
                       "video_dir=?, image_dir=?, interval_min=? WHERE id=?"),
        { sourceType, cameraName, videoDir, imageDir,
          intervalMin < 1 ? 1 : intervalMin, id });
    if (!ok) m_lastError = db->lastError();
    else LogUtil::info("监控", QStringLiteral("保存通道%1: %2 → %3").arg(channelNo).arg(sourceType).arg(cameraName));
    return ok;
}

bool MonitorChannelModel::setEnabled(int channelNo, bool enabled)
{
    MySqlite* db = MySqlite::getInstance();
    if (!db || !db->isOpen()) return false;

    int id = 0;
    if (!ensureRow(channelNo, &id)) return false;

    const bool ok = db->exec(
        QStringLiteral("UPDATE t_monitor_channel SET enable=? WHERE id=?"),
        { enabled ? 1 : 0, id });
    if (!ok) m_lastError = db->lastError();
    else LogUtil::info("监控", QStringLiteral("通道%1 %2").arg(channelNo).arg(enabled ? "开启" : "关闭"));
    return ok;
}

bool MonitorChannelModel::isEnabled(int channelNo) const
{
    MonitorChannelInfo info;
    if (!findByChannelNo(channelNo, &info)) return false;
    return info.enabled;
}
