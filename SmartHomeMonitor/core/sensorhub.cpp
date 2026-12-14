#include "core/sensorhub.h"
#include "core/logutil.h"
#include "core/netconfig.h"
#include "core/settingutil.h"

#include <QDateTime>
#include <QTime>
#include <QAtomicInt>
#include <QMetaType>

SensorHub* SensorHub::m_instance = nullptr;

SensorHub* SensorHub::instance()
{
    if (!m_instance)
        m_instance = new SensorHub();
    return m_instance;
}

void SensorHub::destroy()
{
    if (m_instance) {
        m_instance->stopHub();
        delete m_instance;
        m_instance = nullptr;
    }
}

SensorHub::SensorHub()
{
    // 跨线程信号要传自定义结构体，必须先注册
    qRegisterMetaType<SensorSample>("SensorSample");
    setObjectName(QStringLiteral("SensorHub"));
}

void SensorHub::startHub()
{
    if (m_started)
        return;
    m_started = true;

    if (!SensorBus::instance()->init()) {
        LogUtil::warn("传感器", QStringLiteral("SensorBus 初始化失败：%1")
                      .arg(SensorBus::instance()->lastError()));
    } else {
        // 顺手把 OLED 点亮。失败只 warn 不阻断采集：
        // 屏坏了不该让整个系统的传感器都停摆。
        if (!SensorBus::instance()->oledInit()) {
            LogUtil::warn("传感器", QStringLiteral("OLED 未就绪（%1），状态页不显示")
                          .arg(SensorBus::instance()->lastError()));
        }
    }
    m_stop = false;
    start();
}

void SensorHub::stopHub()
{
    if (!m_started)
        return;
    m_stop = true;
    if (!wait(2000))
        terminate();
    m_started = false;
}

void SensorHub::setPaused(bool paused)
{
    m_paused = paused;
}

bool SensorHub::isPaused() const
{
    return m_paused;
}

SensorSample SensorHub::lastSample() const
{
    QMutexLocker lock(&m_mutex);
    return m_sample;
}

void SensorHub::run()
{
    SensorBus* bus = SensorBus::instance();

    // DHT11 要求两次读取间隔 >=2s，这里 10 tick(2s) 正好
    const int kTickMs       = 200;
    const int kDistEveryTick = 3;
    const int kAdsEveryTick  = 5;
    const int kDhtEveryTick  = 10;

    int tick = 0;
    int dhtFailStreak = 0;

    // ---- 红外：独立监听线程 ----
    //  ★ 为什么必须独立：readIrNec 是阻塞监听（最长 120ms），原先塞在本线程里
    //    每 8 tick 才轮到一次（收听率 7.5%），改成每 tick 也只有 60%，
    //    实测按 10 个键只抓到 1 个。独立线程后是 100% 在听，
    //    且 readIrNec 空闲时用 300us 慢轮询，单核 CPU 占用可忽略。
    //  ★ 为什么用 std::thread 而不是 QThread::create：
    //    板端 Qt 5.11 有 QThread::create，但 PC 端 Qt 5.9.8 是 5.10 才加的，
    //    为了两端同一份代码都能编，这里用 C++11 std::thread。
    m_irThread = std::thread([this] {
        SensorBus* b = SensorBus::instance();
        while (!m_stop) {
            quint32 code = 0;
            if (b->readIrNec(&code))
                emit irKeyReceived(code);   // 跨线程发信号，接收端用 queued
        }
    });

    while (!m_stop) {
        if (m_paused) {
            msleep(kTickMs);
            continue;
        }

        SensorSample s;
        {
            QMutexLocker lock(&m_mutex);
            s = m_sample;          // 继承上一轮的值
        }
        s.timestamp = QDateTime::currentMSecsSinceEpoch();

        // ---- 人体红外：每 tick ----
        const int pir = bus->readPir();
        if (pir >= 0)
            s.pir = pir;

        // ---- 超声波：每 3 tick ----
        if (tick % kDistEveryTick == 0) {
            double cm = 0;
            if (bus->readDistance(&cm)) {
                s.validDist  = true;
                s.distanceCm = cm;
            } else {
                s.validDist = false;
            }
        }

        // ---- ADS1115 四路：每 5 tick ----
        if (tick % kAdsEveryTick == 0) {
            double v[4] = {0, 0, 0, 0};
            if (bus->readAds4(v)) {
                s.validAds = true;
                s.smokeV = v[0];
                s.flameV = v[1];
                s.rainV  = v[2];
                s.lightV = v[3];
            } else {
                s.validAds = false;
            }
        }

        // ---- DHT11：每 10 tick ----
        if (tick % kDhtEveryTick == 0) {
            int t = 0, h = 0;
            if (bus->readDht11(&t, &h)) {
                s.validDht = true;
                s.tempC    = t;
                s.humidity = h;
                // 只在"真掉过线"（连续 >=2 次）才记恢复日志。
                // 偶发 1 次失败是单核抢占的常态，记下来只会把 journal 和 t_log 刷满
                // （OLED 每 2s 刷一次屏，正好把这种抖动放大了，实测每 3 秒一条）
                if (dhtFailStreak >= 2) {
                    LogUtil::info("传感器", QStringLiteral("DHT11 恢复（连续失败 %1 次后读到 %2℃/%3%）")
                                  .arg(dhtFailStreak).arg(t).arg(h));
                }
                dhtFailStreak = 0;
                // 数码管显示：前两位温度、后两位湿度（TM1637 无显存保持，必须主动刷新）
                bus->tm1637ShowTh(t, h);
            } else {
                ++dhtFailStreak;
                // ★ 不要一失败就置 false：
                //   DHT11 在单核上偶发被抢占 1~2 次很常见（命令行测桩能过、进应用就抖），
                //   置 false 会让界面每 2 秒闪一次 "-- / 离线"，PC 端同步过去也一样闪，
                //   看起来像"同步不稳定"，其实是采集抖动。
                //   连续失败 3 次（约 6 秒）才认定真的离线，中间继续显示上一次的值。
                if (dhtFailStreak >= 3)
                    s.validDht = false;
                // 连续失败才报，且每 10 次一条，避免刷屏
                // 同上：第 1 次失败不记，连续 >=2 次才记（且每 10 次一条防刷屏）
                if (dhtFailStreak >= 2 && (dhtFailStreak == 2 || dhtFailStreak % 10 == 0)) {
                    LogUtil::warn("传感器", QStringLiteral("DHT11 读取失败（连续 %1 次）")
                                  .arg(dhtFailStreak));
                }
            }
        }

        {
            QMutexLocker lock(&m_mutex);
            m_sample = s;
        }
        emit sampleReady(s);

        // ---- OLED 状态页：每 10 tick（2s，与 DHT11 同节拍）----
        // 跟 DHT 一起刷是因为屏上的数字主要就是温湿度，跟着它跳最自然；
        // oledShowLines 内部只重写变化的行，正常稳定时一次只传 1~2 行。
        if (tick % kDhtEveryTick == 0)
            refreshOled(s);

        ++tick;
        msleep(kTickMs);
    }

    // 收尾：IR 监听线程退出（readIrNec 最长阻塞 120ms，等它自然结束）
    if (m_irThread.joinable())
        m_irThread.join();
}

// ============================================================
//  OLED 状态页
//
//  8 行 x 21 字符（128 列 / 6 列一个字符）。内容是"答辩时站在板子前面
//  不用点屏幕就知道现在什么状态"：
//    第 1 行 系统名    第 2 行 本机 IP（PC 连的就是它）
//    第 3 行 温湿度    第 4~6 行 三路模拟量 + 是否越阈值
//    第 7 行 人体/距离  第 8 行 布防状态 + 时间
// ============================================================
void SensorHub::refreshOled(const SensorSample& s)
{
    SensorBus* bus = SensorBus::instance();
    if (!bus->oledReady())
        return;

    QStringList L;

    L << QStringLiteral("SMARTHOME MONITOR");

    // 板端的 IP 是 PC 端要填的地址，直接显示在屏上最省事
    L << QStringLiteral("IP %1").arg(NetConfig::localIp(NetConfig::host()));

    if (s.validDht)
        L << QStringLiteral("TEMP %1C  HUM %2%").arg(s.tempC).arg(s.humidity);
    else
        L << QStringLiteral("TEMP --   HUM --");

    const double thS = thresholdSmoke();
    const double thF = thresholdFlame();
    const double thR = thresholdRain();

    if (s.validAds) {
        L << QStringLiteral("SMOKE %1V %2").arg(s.smokeV, 0, 'f', 2)
                .arg(s.smokeV >= thS ? QStringLiteral("ALM") : QStringLiteral("OK"));
        L << QStringLiteral("FLAME %1V %2").arg(s.flameV, 0, 'f', 2)
                .arg(s.flameV <= thF ? QStringLiteral("ALM") : QStringLiteral("OK"));
        L << QStringLiteral("RAIN %1V LGT %2V").arg(s.rainV, 0, 'f', 2)
                .arg(s.lightV, 0, 'f', 2);
    } else {
        L << QStringLiteral("SMOKE --")
          << QStringLiteral("FLAME --")
          << QStringLiteral("RAIN --");
    }

    if (s.validDist)
        L << QStringLiteral("PIR %1 D %2CM")
                .arg(s.pir ? QStringLiteral("HUMAN") : QStringLiteral("NOBODY"))
                .arg(int(s.distanceCm + 0.5));
    else
        L << QStringLiteral("PIR %1 D --CM")
                .arg(s.pir ? QStringLiteral("HUMAN") : QStringLiteral("NOBODY"));

    const bool armed = SettingUtil::getBool(QStringLiteral("arm.enable"), false);
    L << QStringLiteral("ARM %1  %2")
            .arg(armed ? QStringLiteral("ON") : QStringLiteral("OFF"))
            .arg(QTime::currentTime().toString(QStringLiteral("HH:mm")));

    bus->oledShowLines(L);
}

// ------------------------------------------------------------
//  阈值镜像（单位换算成 mV 存整数，避免浮点原子量的兼容问题）
// ------------------------------------------------------------
namespace {
QAtomicInt g_thSmoke(1800);
QAtomicInt g_thFlame(1500);
QAtomicInt g_thRain (1500);
}

void SensorHub::setThresholds(double smokeV, double flameV, double rainV)
{
    g_thSmoke.store(int(smokeV * 1000.0 + 0.5));
    g_thFlame.store(int(flameV * 1000.0 + 0.5));
    g_thRain .store(int(rainV  * 1000.0 + 0.5));
}

double SensorHub::thresholdSmoke() { return g_thSmoke.load() / 1000.0; }
double SensorHub::thresholdFlame() { return g_thFlame.load() / 1000.0; }
double SensorHub::thresholdRain () { return g_thRain .load() / 1000.0; }
