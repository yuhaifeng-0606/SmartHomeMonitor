#ifndef ALARMCONTROLLER_H
#define ALARMCONTROLLER_H

// ============================================================
//  AlarmController —— 报警编排（controller 层，单例）
//
//  P1：报警页查询/处置 + 本地触发占位（结构预留）。
//  P2：接入 LinkageEngine（事件→规则→动作），raiseLocal 会被真正的事件源替代。
// ============================================================

#include <QObject>
#include <QList>
#include <QMap>

#include "model/alarmmodel.h"
#include "core/sensorbus.h"

class AlarmController : public QObject
{
    Q_OBJECT
public:
    static AlarmController* instance();

    QList<AlarmRow> alarms(const QString& type = QString(), int status = -1, int limit = 200);
    int count(const QString& type = QString(), int status = -1);

    // 处置（status: 1处理中 2已处理 3误报）
    bool handle(int id, int status, const QString& remark);

    // 删除一条报警记录
    bool remove(int id);

    // 按时段批量删除（时间格式 yyyy-MM-dd HH:mm:ss）；返回删除条数，-1=失败
    int removeRange(const QString& begin, const QString& end);
    int countRange(const QString& begin, const QString& end);

    // 本地触发一条报警（P1 占位：报警页手动模拟；P2 由 LinkageEngine 调用）
    int raiseLocal(const QString& type, int deviceId, int channelId, const QString& detail);

    QString lastError() const { return m_model.lastError(); }

public slots:
    // 采集线程每轮样本 → 阈值判定 → 报警 + 联动（须在 GUI 线程调用，因写库只用主线程句柄）
    void evaluate(const SensorSample& s);

signals:
    // 新报警产生（界面弹窗/刷新）
    void newAlarm(const AlarmRow& row);

private:
    AlarmController();
    Q_DISABLE_COPY(AlarmController)

    // 单个事件：active=当前是否越限；detail=详情文案
    void evaluateOne(const QString& type, bool active, const QString& detail);
    void triggerActions();   // 蜂鸣器短鸣 + （可选）继电器脉冲

    AlarmModel m_model;
    QMap<QString, bool>  m_armed;      // 上次是否处于越限（用于边沿触发）
    QMap<QString, qint64> m_lastFire;  // 上次报警时间，抑制重复刷屏
};

#endif // ALARMCONTROLLER_H
