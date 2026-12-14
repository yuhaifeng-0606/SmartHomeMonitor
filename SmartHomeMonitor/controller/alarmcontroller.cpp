#include "alarmcontroller.h"
#include "core/settingutil.h"
#include "core/datasource.h"
#include "core/logutil.h"

#include <QDateTime>
#include <QTimer>

AlarmController::AlarmController() {}

AlarmController* AlarmController::instance()
{
    static AlarmController* s = nullptr;
    if (!s) s = new AlarmController();
    return s;
}

QList<AlarmRow> AlarmController::alarms(const QString& type, int status, int limit)
{
    return m_model.query(type, status, limit);
}

int AlarmController::count(const QString& type, int status)
{
    return m_model.count(type, status);
}

bool AlarmController::handle(int id, int status, const QString& remark)
{
    return m_model.handle(id, status, remark);
}

bool AlarmController::remove(int id)
{
    return m_model.remove(id);
}

int AlarmController::removeRange(const QString& begin, const QString& end)
{
    return m_model.removeRange(begin, end);
}

int AlarmController::countRange(const QString& begin, const QString& end)
{
    return m_model.countRange(begin, end);
}

int AlarmController::raiseLocal(const QString& type, int deviceId, int channelId, const QString& detail)
{
    const int id = m_model.add(type, deviceId, channelId, detail);
    if (id > 0) {
        // 广播给界面
        const QList<AlarmRow> rows = m_model.query(type, 0, 1);
        if (!rows.isEmpty())
            emit newAlarm(rows.first());
    }
    return id;
}

// ------------------------------------------------------------
//  报警联动判定（二期）
//  输入是采集线程每轮的样本，这里在 GUI 线程做阈值比较：
//    · 布防未开（arm.enable=0）直接不判
//    · 用"边沿触发"：越限由假变真才报一次，恢复后重新武装，避免持续越限刷屏
//    · 同类型再报至少间隔 8 秒
//  动作：写 t_alarm + 蜂鸣器短鸣（alarm.buzzer.enable=1 时）
// ------------------------------------------------------------
void AlarmController::evaluate(const SensorSample& s)
{
    if (!SettingUtil::getBool(QStringLiteral("arm.enable"), false))
        return;

    const double smokeV = SettingUtil::getDouble(QStringLiteral("alarm.smoke.v"), 1.80);
    const double flameV = SettingUtil::getDouble(QStringLiteral("alarm.flame.v"), 1.50);
    const double rainV  = SettingUtil::getDouble(QStringLiteral("alarm.rain.v"), 1.50);

    evaluateOne(QStringLiteral("smoke"), s.validAds && s.smokeV > smokeV,
                QStringLiteral("烟雾 %1 V（阈值 %2）").arg(s.smokeV, 0, 'f', 3).arg(smokeV, 0, 'f', 2));
    evaluateOne(QStringLiteral("fire"), s.validAds && s.flameV < flameV,
                QStringLiteral("火焰 %1 V（阈值 %2）").arg(s.flameV, 0, 'f', 3).arg(flameV, 0, 'f', 2));
    evaluateOne(QStringLiteral("pir"), s.pir == 1,
                QStringLiteral("检测到人体活动"));
    evaluateOne(QStringLiteral("rain"), s.validAds && s.rainV < rainV,
                QStringLiteral("雨滴 %1 V（阈值 %2）").arg(s.rainV, 0, 'f', 3).arg(rainV, 0, 'f', 2));
}

void AlarmController::evaluateOne(const QString& type, bool active, const QString& detail)
{
    const bool wasArmed = m_armed.value(type, false);
    m_armed.insert(type, active);

    // 只在"由不越限 → 越限"的上升沿报一次
    if (!active || wasArmed)
        return;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastFire.value(type, 0) < 8000)
        return;   // 8 秒内同类型只报一次

    m_lastFire.insert(type, now);

    if (raiseLocal(type, 0, 0, detail) > 0)
        triggerActions();
}

void AlarmController::triggerActions()
{
    SensorBus* bus = SensorBus::instance();
    if (!bus || !bus->isReady())
        return;

    // ① 蜂鸣器短鸣（★ 用户手动开着蜂鸣器时不要抢：否则刚点开就被 300ms 关了）
    if (SettingUtil::getBool(QStringLiteral("alarm.buzzer.enable"), true)
        && !DataSource::instance()->isManualBuzzerOn()) {
        bus->setPin(SensorBus::PinBuzzer, false);   // 低电平响
        QTimer::singleShot(300, [bus] { bus->setPin(SensorBus::PinBuzzer, true); });
    }

    // ② 继电器脉冲（默认关，避免和手动开关抢同一个继电器；需要时在设置里开 alarm.relay.enable）
    if (SettingUtil::getBool(QStringLiteral("alarm.relay.enable"), false)) {
        bus->setPin(SensorBus::PinRelay1, true);
        QTimer::singleShot(2000, [bus] { bus->setPin(SensorBus::PinRelay1, false); });
    }
}
