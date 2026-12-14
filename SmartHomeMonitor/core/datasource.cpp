#include "core/datasource.h"
#include "core/sensorhub.h"
#include "core/settingutil.h"
#include "core/syncprotocol.h"
#include "core/syncserver.h"
#include "core/netconfig.h"
#include "core/logutil.h"
#include "core/audiolink.h"
#include "net/remoteclient.h"

DataSource* DataSource::m_instance = nullptr;

DataSource* DataSource::instance()
{
    if (!m_instance)
        m_instance = new DataSource();
    return m_instance;
}

void DataSource::destroy()
{
    if (m_instance) {
        m_instance->stop();
        delete m_instance;
        m_instance = nullptr;
    }
}

DataSource::DataSource()
{
    setObjectName(QStringLiteral("DataSource"));
    qRegisterMetaType<SensorSample>("SensorSample");
}

void DataSource::start()
{
    if (m_started) return;
    m_started = true;

    // ---- 判定本机是否有硬件 ----
    // SensorBus::init() 在 PC 上必然失败（没有 /dev/mem、没有 gpio sysfs），
    // 这正好是"我是不是板子"最可靠的判据，比看平台名猜要稳。
    SensorBus* bus = SensorBus::instance();
    const bool hw = bus->init();
    m_remote = !hw;

    if (!m_remote) {
        // ---------------- 本机模式（板端） ----------------
        m_status = QStringLiteral("本机采集");
        LogUtil::info("数据源", QStringLiteral("本机模式：GPIO 就绪，启动采集线程与同步服务"));

        SensorHub* hub = SensorHub::instance();
        connect(hub, &SensorHub::sampleReady, this, &DataSource::onLocalSample,
                Qt::QueuedConnection);
        connect(hub, &SensorHub::irKeyReceived, this, &DataSource::irKeyReceived,
                Qt::QueuedConnection);
        hub->startHub();

        // 板端对外开服务，等 PC 来取数据。
        // 端口从配置读（config/network.ini 的 listenPort 或 t_setting.sync.port），
        // 换端口不用改代码：改 ini → systemctl restart smarthomemonitor
        NetConfig::ensureIni();
        SyncServer::instance()->start(NetConfig::listenPort());

        // ---- P3 音频：板端录音 → 推给 PC；同时本机也透出给界面 ----
        AudioLink* al = AudioLink::instance();
        al->probe();
        connect(al, &AudioLink::recordChunk, this, &DataSource::audioChunk);
        connect(al, &AudioLink::recordStopped,
                this, [this](const QByteArray&) { emit audioEnd(); });
        connect(al, &AudioLink::recordChunk,  SyncServer::instance(), &SyncServer::sendAudio);
        connect(al, &AudioLink::recordStopped, [](const QByteArray&) {
            SyncServer::instance()->sendAudioEnd();
        });
        // PC 端把对话状态/文本回传（CHAT 命令），转发给语音页
        connect(SyncServer::instance(), &SyncServer::chatReceived,
                this, &DataSource::chatUpdate);
    } else {
        // ---------------- 远程模式（PC 端） ----------------
        // 地址/端口统一走 NetConfig（t_setting > config/network.ini > 内置默认）。
        // host 填 auto 时这里会先广播找板子，DHCP 换 IP 也不用改配置。
        NetConfig::ensureIni();
        const NetConfig::Endpoint ep = NetConfig::resolve(1200);
        const QString host = ep.host;
        const quint16 port = ep.port;
        m_status = QStringLiteral("远程 %1:%2（%3）").arg(host).arg(port).arg(ep.source);
        LogUtil::info("数据源", QStringLiteral("远程模式：本机无 GPIO，从 %1:%2 取数据（%3）")
                                .arg(host).arg(port).arg(ep.source));

        RemoteClient* rc = RemoteClient::instance();
        connect(rc, &RemoteClient::sampleReady, this, &DataSource::sampleReady);
        connect(rc, &RemoteClient::connectedChanged,
                this, &DataSource::remoteConnectedChanged);
        connect(rc, &RemoteClient::audioChunk, this, &DataSource::audioChunk);
        connect(rc, &RemoteClient::audioEnd,   this, &DataSource::audioEnd);
        rc->start(host, port);
    }

    emit modeChanged();
}

void DataSource::stop()
{
    if (!m_started) return;
    m_started = false;

    if (m_remote) {
        RemoteClient::instance()->stop();
    } else {
        SensorHub::instance()->stopHub();
        SyncServer::instance()->stop();
    }
}

SensorSample DataSource::lastSample() const
{
    return m_remote ? RemoteClient::instance()->lastSample()
                    : SensorHub::instance()->lastSample();
}

bool DataSource::isRemote() const
{
    // 还没 start（比如 --screenshot 离屏截图、或设置页比数据源先建）时，
    // 也要能给出正确答案：Windows 上没有 /dev/mem，一定是远程。
    // 有这一层兜底，页面显示的"数据来源"就不会在启动前后自相矛盾。
    if (!m_started)
        return !SensorBus::hardwareAvailable();
    return m_remote;
}

bool DataSource::isReady() const
{
    if (!m_started)
        return false;
    return m_remote ? RemoteClient::instance()->isConnected()
                    : SensorBus::instance()->isReady();
}

QString DataSource::sourceText() const
{
    if (isRemote()) {
        // 未 start 时 RemoteClient 还没拿到地址，直接读配置（和 start() 同一来源）
        if (m_started) {
            RemoteClient* rc = RemoteClient::instance();
            return QStringLiteral("板端 %1:%2").arg(rc->host()).arg(rc->port());
        }
        return QStringLiteral("板端 %1:%2")
            .arg(NetConfig::host())
            .arg(NetConfig::port());
    }
    return QStringLiteral("本机采集");
}

QString DataSource::statusText() const
{
    if (isRemote()) {
        if (!m_started) return QStringLiteral("未启动（等待进入主界面）");
        return RemoteClient::instance()->stateText();
    }
    return SensorBus::instance()->isReady() ? QStringLiteral("本机 GPIO 正常")
                                            : QStringLiteral("本机 GPIO 不可用");
}

void DataSource::onLocalSample(const SensorSample& s)
{
    // 板端自己也留一份给同步服务广播（SyncServer 只在板端活着）
    SyncServer::instance()->onSample(s);
    emit sampleReady(s);
}

void DataSource::setPin(int gpio, bool on)
{
    // ★ 语义统一约定：on = true 表示"设备动起来 / 响起来 / 亮起来"，
    //   **不是** GPIO 电平。极性翻译只做一次，放在这里：
    //     蜂鸣器低电平触发 → on=true 要写 0
    //     LED / 风扇 / 继电器高电平有效 → on=true 写 1
    //   远程模式发的是这个语义值，由板端 SyncServer 再翻成电平
    //   （这样 PC 端永远不用知道板子上哪个脚是高有效还是低有效）。
    const bool level = (gpio == SensorBus::PinBuzzer) ? !on : on;

    // 记下"人手操作后的蜂鸣器状态"，供报警/红外短鸣前判断（见 datasource.h）
    if (gpio == SensorBus::PinBuzzer)
        m_manualBuzzer = on;
    m_outState.insert(gpio, on);   // 执行器状态缓存（小程序上报用）

    if (isRemote()) {
        RemoteClient::instance()->setPin(gpio, on);
        return;
    }
    SensorBus::instance()->setPin(gpio, level);
}

int DataSource::servoToggle()
{
    if (isRemote()) {
        // 舵机角度只有板子知道，异步回一个 "servo" 事件。
        // 这里返回 -1 表示"已发出，结果异步"，调用方不要用返回值判失败。
        RemoteClient::instance()->servo();
        return -2;
    }
    return SensorBus::instance()->servoToggle();
}

int DataSource::servoAngle() const
{
    if (m_remote)
        return -1;                       // PC 端不掌握舵机角度，靠板端上报
    return SensorBus::instance()->servoAngle();
}

// ---- 布防：唯一入口 ----
//   本机（板端）操作：写配置 + 广播给界面（SyncServer 再把这次变更推给 PC）
//   远程（PC）操作：同上，再把值推给板端
void DataSource::applyArm(bool on)
{
    const QString v = on ? QStringLiteral("1") : QStringLiteral("0");
    SettingUtil::set(QStringLiteral("arm.enable"), v);
    emit settingChanged(QStringLiteral("arm.enable"), v);
}

void DataSource::setArm(bool on)
{
    applyArm(on);
    if (isRemote())                          // PC 端还要把配置推给板端
        pushSetting(QStringLiteral("arm.enable"), on ? QStringLiteral("1") : QStringLiteral("0"));
}

void DataSource::applyThresholds(double smokeV, double flameV, double rainV)
{
    const QString s = QString::number(smokeV, 'f', 2);
    const QString f = QString::number(flameV, 'f', 2);
    const QString r = QString::number(rainV, 'f', 2);

    SettingUtil::set(QStringLiteral("alarm.smoke.v"), s);
    SettingUtil::set(QStringLiteral("alarm.flame.v"), f);
    SettingUtil::set(QStringLiteral("alarm.rain.v"), r);
    SensorHub::setThresholds(smokeV, flameV, rainV);   // OLED/采集线程的判定镜像

    // 一个 key 带三个值，设置页收到就整体刷新
    emit settingChanged(QStringLiteral("threshold"), s + QLatin1Char(',') + f + QLatin1Char(',') + r);
}

void DataSource::setThresholds(double smokeV, double flameV, double rainV)
{
    applyThresholds(smokeV, flameV, rainV);

    if (isRemote()) {
        pushSetting(QStringLiteral("alarm.smoke.v"), QString::number(smokeV, 'f', 2));
        pushSetting(QStringLiteral("alarm.flame.v"), QString::number(flameV, 'f', 2));
        pushSetting(QStringLiteral("alarm.rain.v"), QString::number(rainV, 'f', 2));
    }
}

// 应用对端下发的配置：只应用，不回推（否则两端互相触发）
void DataSource::applyRemoteSetting(const QString& key, const QString& value)
{
    if (key == QLatin1String("arm.enable")) {
        applyArm(value == QLatin1String("1"));
        return;
    }

    // 聚合阈值（板端广播用 "threshold" 一次带三个值）
    if (key == QLatin1String("threshold")) {
        const QStringList p = value.split(QLatin1Char(','));
        if (p.size() == 3)
            applyThresholds(p.at(0).toDouble(), p.at(1).toDouble(), p.at(2).toDouble());
        return;
    }

    // 单个阈值 key（PC 的 SET 是一条一个 key）：改完按三项当前值重算镜像
    if (key == QLatin1String("alarm.smoke.v") || key == QLatin1String("alarm.flame.v")
        || key == QLatin1String("alarm.rain.v")) {
        SettingUtil::set(key, value);
        const double s = SettingUtil::get(QStringLiteral("alarm.smoke.v")).toDouble();
        const double f = SettingUtil::get(QStringLiteral("alarm.flame.v")).toDouble();
        const double r = SettingUtil::get(QStringLiteral("alarm.rain.v")).toDouble();
        applyThresholds(s, f, r);
        return;
    }

    SettingUtil::set(key, value);
    emit settingChanged(key, value);
}

void DataSource::pushSetting(const QString& key, const QString& value)
{
    if (isRemote())
        RemoteClient::instance()->setSetting(key, value);
}

void DataSource::startRecord()
{
    if (isRemote()) {
        RemoteClient::instance()->startRecord();
        return;
    }
    AudioLink::instance()->startRecord();
}

void DataSource::stopRecord()
{
    if (isRemote()) {
        RemoteClient::instance()->stopRecord();
        return;
    }
    AudioLink::instance()->stopRecord();
}

void DataSource::playTts(const QByteArray& pcm, int sampleRate)
{
    if (pcm.isEmpty())
        return;
    if (isRemote()) {
        RemoteClient::instance()->sendTts(pcm, sampleRate);
        return;
    }
    AudioLink::instance()->playPcm(pcm, sampleRate);
}
