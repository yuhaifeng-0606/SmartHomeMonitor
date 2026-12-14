#ifndef MONITORCHANNELMODEL_H
#define MONITORCHANNELMODEL_H

// ============================================================
//  MonitorChannelModel —— 一路监控通道的业务规则（model 层）
//
//  MVC 里的 M：监控通道信息的唯一数据入口，界面不写 SQL，只通过
//  MonitorController 调这里。
//
//  表结构（guide/schema.sql 的 t_monitor_channel）：
//      id, channel_no, source_type, camera_name, video_dir, image_dir, interval_min, enable
// ============================================================

#include <QString>
#include <QStringList>
#include <QList>

struct MonitorChannelInfo
{
    int     id          = 0;
    int     channelNo   = 0;       // 1~4
    QString sourceType  = QStringLiteral("local");  // local / rtsp
    QString cameraName;            // local:/dev/video0 或 dshow 名；rtsp:rtsp://...
    QString videoDir;              // h264/mp4 存储目录（不写 eMMC）
    QString imageDir;              // 抓图目录
    int     intervalMin = 1;       // 分片间隔(分钟)
    bool    enabled     = false;

    bool exists() const { return id > 0; }
};

class MonitorChannelModel
{
public:
    MonitorChannelModel();

    static int channelCount() { return 4; }

    // 取一路信息；库里没这行返回 false（不写库）
    bool findByChannelNo(int channelNo, MonitorChannelInfo* out) const;

    // 取全部 4 路；缺的行补默认值（channelNo 正确、id=0），不写库
    QList<MonitorChannelInfo> listAll() const;

    // 保存一路（库里没有该路就自动 INSERT）
    bool saveChannel(int channelNo, const QString& sourceType,
                     const QString& cameraName, const QString& videoDir,
                     const QString& imageDir, int intervalMin);

    // 开启/关闭一路（写 enable）
    bool setEnabled(int channelNo, bool enabled);
    bool isEnabled(int channelNo) const;

    QString lastError() const { return m_lastError; }

private:
    bool ensureRow(int channelNo, int* outId);

    mutable QString m_lastError;
};

#endif // MONITORCHANNELMODEL_H
