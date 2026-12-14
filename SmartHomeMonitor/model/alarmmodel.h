#ifndef ALARMMODEL_H
#define ALARMMODEL_H

// ============================================================
//  AlarmModel —— 报警记录的数据层（model 层）
//
//  t_alarm 一行：
//    id, type, device_id, channel_id, detail, status, handle_by, handle_time, create_time
//
//  事件类型 type：
//    motion(移动) smoke(烟雾) fire(火焰) pir(人体) rain(雨滴)
//    sound(声音) distance(距离越界) device_off(设备离线)
//
//  处理状态 status：0=未处理 1=处理中 2=已处理 3=误报
// ============================================================

#include <QString>
#include <QList>

struct AlarmRow
{
    int     id         = 0;
    QString type;
    int     deviceId   = 0;
    int     channelId  = 0;
    QString detail;
    int     status     = 0;
    QString handleBy;
    QString handleTime;
    QString createTime;

    QString typeText() const;
    QString statusText() const;
};

class AlarmModel
{
public:
    AlarmModel();

    // 新增一条报警（写 t_alarm，status=0）
    int add(const QString& type, int deviceId, int channelId, const QString& detail);

    // 查询。type 空串 = 不限；status < 0 = 不限；limit 0 = 取 200
    QList<AlarmRow> query(const QString& type = QString(), int status = -1, int limit = 200);

    // 处置：改状态 + 记处理人/时间
    bool handle(int id, int status, const QString& remark);

    // 删除一条报警记录
    bool remove(int id);

    // 删除 [begin, end) 时间段内的全部报警（时间格式 yyyy-MM-dd HH:mm:ss）
    // 返回删除条数，-1 = 执行失败
    int removeRange(const QString& begin, const QString& end);

    // 统计 [begin, end) 时间段内的报警条数（删除前预览用）
    int countRange(const QString& begin, const QString& end);

    int count(const QString& type = QString(), int status = -1);

    // ---- 远程同步（板端 ↔ PC 端，见 core/syncprotocol.h）----
    // 板端用：取 id > sinceId 的报警，按 id 升序（增量同步不会漏、不会重）
    QList<AlarmRow> querySince(int sinceId, int limit = 200);
    // 板端用：本地最大 id（客户端凭它算下次从哪同步）
    int maxId();
    // PC 端用：把板端一行原样落地，**保留原 id**。
    // 保留 id 是整套同步的关键：PC 端删一条、板端再新增，两边 id 不会错位。
    bool importRow(const AlarmRow& a);

    QString lastError() const { return m_lastError; }

private:
    QString m_lastError;
};

#endif // ALARMMODEL_H
