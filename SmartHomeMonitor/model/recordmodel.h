#ifndef RECORDMODEL_H
#define RECORDMODEL_H

// ============================================================
//  RecordModel —— 录像记录的数据层（model 层）
//
//  t_record 一行：
//    id, channel_no, path, start_time, end_time, size
//
//  回放页从这里列出已存录像，选中后交给 PlaybackThread 播放。
// ============================================================

#include <QString>
#include <QStringList>
#include <QList>

struct RecordRow
{
    int     id         = 0;
    int     channelNo  = 0;
    QString path;               // mp4 完整路径
    QString startTime;
    QString endTime;
    int     size       = 0;     // 字节

    QString sizeText() const;   // 人类可读（KB/MB）
};

class RecordModel
{
public:
    RecordModel();

    // 新增一条录像记录
    bool add(int channelNo, const QString& path,
             const QString& startTime, const QString& endTime, int size);

    // 列出录像（channelNo=0 表示全部；limit 0 = 200 条，按时间倒序）
    QList<RecordRow> list(int channelNo = 0, int limit = 200);

    // 删除一条录像记录（只删 DB 行，文件由调用方决定是否删）
    bool remove(int id);

    // 删除 [begin, end) 内开始的录像记录（按 start_time 比较，格式 yyyy-MM-dd HH:mm:ss）
    // 只删 DB 行；返回被删除记录的文件路径，交给调用方删文件。失败返回空表。
    QStringList removeRange(const QString& begin, const QString& end);

    // 统计 [begin, end) 内的录像条数（删除前预览用）
    int countRange(const QString& begin, const QString& end);

    // ---- 远程同步（板端 ↔ PC 端，见 core/syncprotocol.h）----
    QList<RecordRow> querySince(int sinceId, int limit = 200);
    int maxId();
    bool importRow(const RecordRow& r);

    // ---- 全量对账（板端删了记录，客户端镜像必须跟着删，否则两端口径不一致）----
    // 增量同步只增不减：板端删掉的记录，PC 端靠 maxId 游标永远发现不了。
    // 所以每次收到 records 响应都带一份 id 全集，客户端据此删掉自己多出来的行。
    QList<int> allIds();
    int removeNotIn(const QList<int>& keep);   // 返回实际删掉的行数

    QString lastError() const { return m_lastError; }

private:
    QString m_lastError;
};

#endif // RECORDMODEL_H
