#include "net/mqttbridge.h"

#include <QSerialPort>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

#include "core/datasource.h"
#include "core/sensorhub.h"
#include "core/settingutil.h"
#include "core/syncprotocol.h"
#include "core/logutil.h"
#include "model/alarmmodel.h"

MqttBridge* MqttBridge::m_instance = nullptr;

MqttBridge* MqttBridge::instance()
{
    if (!m_instance)
        m_instance = new MqttBridge();
    return m_instance;
}

void MqttBridge::destroy()
{
    delete m_instance;
    m_instance = nullptr;
}

MqttBridge::MqttBridge()
{
    setObjectName(QStringLiteral("MqttBridge"));
}

MqttBridge::~MqttBridge()
{
    stop();
}

// ------------------------------------------------------------------
//  启动：打开串口 + 挂采集回调 + 1s 上报
// ------------------------------------------------------------------
void MqttBridge::start(const QString& portName)
{
    if (m_ser)
        return;

    m_ser = new QSerialPort(this);
    m_ser->setPortName(portName);
    m_ser->setBaudRate(115200);              // 与固件 Serial.begin(115200) 一致
    m_ser->setDataBits(QSerialPort::Data8);
    m_ser->setParity(QSerialPort::NoParity);
    m_ser->setStopBits(QSerialPort::OneStop);
    m_ser->setFlowControl(QSerialPort::NoFlowControl);

    if (!m_ser->open(QIODevice::ReadWrite)) {
        LogUtil::warn("ESP", QStringLiteral("打不开 %1：%2").arg(portName, m_ser->errorString()));
        m_ser->deleteLater();
        m_ser = nullptr;
        return;
    }

    connect(m_ser, &QSerialPort::readyRead, this, &MqttBridge::onReadyRead);
    connect(DataSource::instance(), &DataSource::sampleReady,
            this, &MqttBridge::onSample, Qt::QueuedConnection);

    m_tick = new QTimer(this);
    connect(m_tick, &QTimer::timeout, this, &MqttBridge::onReportTick);
    m_tick->start(1000);

    LogUtil::info("ESP", QStringLiteral("串口桥接已启动 %1 @115200").arg(portName));
}

void MqttBridge::stop()
{
    if (m_tick) { m_tick->stop(); m_tick->deleteLater(); m_tick = nullptr; }
    if (m_ser)  { m_ser->close(); m_ser->deleteLater(); m_ser = nullptr; }
}

bool MqttBridge::isReady() const
{
    return m_ser && m_ser->isOpen();
}

// ------------------------------------------------------------------
//  上行：采集缓存 → 1s 拼一次 JSON
// ------------------------------------------------------------------
void MqttBridge::onSample(const SensorSample& s)
{
    m_last = s;
    m_hasSample = true;
}

QString MqttBridge::buildReport() const
{
    // 与 OLED/报警页同一套阈值口径：烟雾越高越危险，火焰/雨滴越低越危险
    const bool smoke = m_last.validAds && m_last.smokeV >= SensorHub::thresholdSmoke();
    const bool fire  = m_last.validAds && m_last.flameV <= SensorHub::thresholdFlame();
    const bool rain  = m_last.validAds && m_last.rainV  <= SensorHub::thresholdRain();
    const bool arm   = SettingUtil::get(QStringLiteral("arm.enable")) == QLatin1String("1");
    const bool alarm = arm && (smoke || fire || rain);

    QJsonObject o;
    // 温湿度/距离/光敏读不到时不发这个键（小程序侧判 null 显示 "--"），
    // 不要发 0 —— 0℃ 是"冷"，和"没读到"是两回事。
    if (m_last.validDht) {
        o.insert(QStringLiteral("t"), m_last.tempC);
        o.insert(QStringLiteral("h"), m_last.humidity);
    }
    o.insert(QStringLiteral("smoke"), smoke ? 1 : 0);
    o.insert(QStringLiteral("fire"),  fire ? 1 : 0);
    o.insert(QStringLiteral("rain"),  rain ? 1 : 0);
    if (m_last.validAds) {
        // 光敏：实测是"光越强电压越低"（分压点在光敏与地之间）。
        //   强光 0.066V / 正常室内光 0.711V / 遮暗更高 → 低于阈值判"亮"。
        //   （Phase 7c 写的"强光上升"与实际接线相反，以实测为准。）
        o.insert(QStringLiteral("light"), m_last.lightV < 0.5 ? 1 : 0);
        o.insert(QStringLiteral("lightV"), m_last.lightV);
    }
    o.insert(QStringLiteral("pir"), m_last.pir ? 1 : 0);
    if (m_last.validDist)
        o.insert(QStringLiteral("dist"), int(m_last.distanceCm));
    o.insert(QStringLiteral("arm"),   arm ? 1 : 0);
    o.insert(QStringLiteral("alarm"), alarm ? 1 : 0);

    // 当前报警阈值（小程序安防区显示 + 反向同步用；板端/PC 保存后这里跟着变）
    o.insert(QStringLiteral("thS"), SensorHub::thresholdSmoke());
    o.insert(QStringLiteral("thF"), SensorHub::thresholdFlame());
    o.insert(QStringLiteral("thR"), SensorHub::thresholdRain());

    // 执行器真实状态（含触摸屏/红外操作的），环境页要用
    DataSource* ds = DataSource::instance();
    o.insert(QStringLiteral("led"),    ds->outState(SensorBus::PinLed)    ? 1 : 0);
    o.insert(QStringLiteral("fan"),    ds->outState(SensorBus::PinFan)    ? 1 : 0);
    o.insert(QStringLiteral("relay"),  ds->outState(SensorBus::PinRelay1) ? 1 : 0);
    o.insert(QStringLiteral("relay1"), ds->outState(SensorBus::PinRelay1) ? 1 : 0);
    o.insert(QStringLiteral("relay2"), ds->outState(SensorBus::PinRelay2) ? 1 : 0);
    o.insert(QStringLiteral("buzzer"), ds->outState(SensorBus::PinBuzzer) ? 1 : 0);
    // 舵机角度（0/90）——小程序环境页要显示"归位/转向"
    const int servoAng = ds->servoAngle();
    if (servoAng >= 0)
        o.insert(QStringLiteral("servo"), servoAng);

    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void MqttBridge::onReportTick()
{
    if (!m_ser || !m_hasSample)
        return;
    m_ser->write(buildReport().toUtf8() + '\n');
}

// ------------------------------------------------------------------
//  下行：ESP 透传的 cmd JSON
// ------------------------------------------------------------------
void MqttBridge::onReadyRead()
{
    m_buf += m_ser->readAll();
    int nl;
    while ((nl = m_buf.indexOf('\n')) >= 0) {
        const QByteArray line = m_buf.left(nl).trimmed();
        m_buf.remove(0, nl + 1);
        if (!line.isEmpty())
            handleLine(QString::fromUtf8(line));
    }
    if (m_buf.size() > 4096)                 // 防异常数据把缓冲撑爆
        m_buf.clear();
}

void MqttBridge::handleLine(const QString& line)
{
    if (line.startsWith(QLatin1Char('#')))
        return;                              // ESP 诊断行（#WIFI OK / #HB ...）

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return;
    const QJsonObject o = doc.object();

    // 控制指令
    if (o.contains(QStringLiteral("dev"))) {
        execCommand(o.value(QStringLiteral("dev")).toString(),
                    o.value(QStringLiteral("val")).toInt());
        return;
    }

    // 阈值下发（小程序安防区改阈值）
    if (o.contains(QStringLiteral("threshold"))) {
        const QJsonObject t = o.value(QStringLiteral("threshold")).toObject();
        const double s = t.value(QStringLiteral("smoke")).toDouble(SensorHub::thresholdSmoke());
        const double f = t.value(QStringLiteral("flame")).toDouble(SensorHub::thresholdFlame());
        const double r = t.value(QStringLiteral("rain")).toDouble(SensorHub::thresholdRain());
        DataSource::instance()->setThresholds(s, f, r);
        LogUtil::info("ESP", QStringLiteral("小程序改阈值：烟雾%1V/火焰%2V/雨滴%3V")
                      .arg(s, 0, 'f', 2).arg(f, 0, 'f', 2).arg(r, 0, 'f', 2));
        return;
    }

    // 查询类请求（报警记录）
    if (o.contains(QStringLiteral("req"))) {
        const QString req = o.value(QStringLiteral("req")).toString();
        if (req == QLatin1String("alarm_list")) {
            sendAlarmList();
        } else if (req == QLatin1String("alarm_del")) {
            AlarmModel model;
            const int id = o.value(QStringLiteral("id")).toInt();
            const bool ok = model.remove(id);
            QJsonObject r;
            r.insert(QStringLiteral("ev"), QStringLiteral("alarm_del"));
            r.insert(QStringLiteral("ok"), ok ? 1 : 0);
            r.insert(QStringLiteral("id"), id);
            if (m_ser)
                m_ser->write(QJsonDocument(r).toJson(QJsonDocument::Compact) + '\n');
            if (ok) {
                LogUtil::info("ESP", QStringLiteral("小程序：删除报警记录 #%1").arg(id));
                sendAlarmList();                 // 删完推最新列表，小程序不用再请求
            }
        }
    }
}

// 把最近 30 条报警推给小程序（小程序按此渲染列表）
void MqttBridge::sendAlarmList()
{
    AlarmModel model;
    const QList<AlarmRow> rows = model.query(QString(), -1, 30);

    QJsonArray arr;
    for (const AlarmRow& r : rows) {
        QJsonObject j;
        j.insert(QStringLiteral("id"),     r.id);
        j.insert(QStringLiteral("type"),   r.typeText());
        j.insert(QStringLiteral("detail"), r.detail);
        j.insert(QStringLiteral("time"),   r.createTime);
        j.insert(QStringLiteral("status"), r.statusText());
        arr.append(j);
    }
    QJsonObject o;
    o.insert(QStringLiteral("ev"),   QStringLiteral("alarm_list"));
    o.insert(QStringLiteral("rows"), arr);
    if (m_ser)
        m_ser->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
}

void MqttBridge::execCommand(const QString& dev, int val)
{
    const bool on = (val != 0);

    // 布防/撤防：走 DataSource::setArm（写配置 + 广播，设置页/触摸屏都能同步）
    if (dev == QLatin1String("arm")) {
        DataSource::instance()->setArm(on);
        LogUtil::info("ESP", on ? QStringLiteral("小程序：布防") : QStringLiteral("小程序：撤防"));
        emit cmdReceived(dev, val);
        return;
    }

    // 舵机：0°/90° 往返（跟触摸屏、红外键4 同一个入口）
    if (dev == QLatin1String("servo")) {
        const int angle = DataSource::instance()->servoToggle();
        LogUtil::info("ESP", QStringLiteral("小程序：舵机 → %1°").arg(angle));
        emit cmdReceived(dev, angle);
        return;
    }

    // 继电器/风扇/蜂鸣器/LED：走和触摸屏一样的 setPin。
    // ★ 小程序里的 "relay" 就是板端的 relay1（界面上只有一路"继电器"），
    //   这里做别名，别让引脚映射表去认识小程序的前端命名。
    QString devKey = dev;
    if (dev == QLatin1String("relay"))
        devKey = QStringLiteral("relay1");

    const int gpio = Sync::pinFromName(devKey);
    if (gpio < 0) {
        LogUtil::warn("ESP", QStringLiteral("小程序指令里的设备不认识：%1").arg(dev));
        return;
    }
    DataSource::instance()->setPin(gpio, on);
    LogUtil::info("ESP", QStringLiteral("小程序：%1 → %2").arg(dev, on ? QStringLiteral("开")
                                                                     : QStringLiteral("关")));
    emit cmdReceived(dev, val);
}
