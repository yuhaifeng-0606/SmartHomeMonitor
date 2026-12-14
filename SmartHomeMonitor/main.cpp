#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QDir>
#include <QStackedWidget>
#include <QElapsedTimer>
#include <QThread>
#include <QEventLoop>
#include <QTimer>
#include <QProcess>      // §3.6 NAS 掉线自动重挂（调 net/nas-mount.sh）
#include <QTextStream>
#include <QTextCodec>

#include "data/mysqlite.h"
#include "data/dbinit.h"
#include "core/global.h"
#include "core/appcontext.h"
#include "core/logutil.h"
#include "core/datasource.h"
#include "core/sensorhub.h"
#include "core/sensorbus.h"
#include "core/settingutil.h"
#include "core/syncserver.h"
#include "core/netconfig.h"
#include "core/storagepath.h"   // --storage：录像到底写哪儿（NAS / U 盘 / 本机）
#include "core/audiolink.h"     // P3 --audiotest：录音/放音设备自检
#include "ai/speechengine.h"    // P3：PC 端语音推理引擎（远程模式启用）
#include "core/syncprotocol.h"
#include "net/remoteclient.h"
#include "net/mqttbridge.h"    // P4：板端 ↔ ESP-01S 串口桥接（小程序遥控）
#include "net/nfslauncher.h"   // PC 端：看护 WinNFSd（板端录像直写共享目录靠它）
#include "model/recordmodel.h"
#include "video/surveillancethread.h"   // --recordtest：录像直写 NAS 的实证
#include "video/playbackthread.h"       // --playtest：回放链路自检
#include "controller/alarmcontroller.h"
#include "view/loginwin.h"
#include "view/mainwin.h"
#include "view/screenfit.h"
#include "view/dashboardview.h"
#include "view/monitorview.h"
#include "view/playbackview.h"
#include "view/alarmview.h"
#include "view/envview.h"
#include "view/voiceview.h"
#include "view/settingview.h"

namespace {

// ------------------------------------------------------------------
//  红外键 → 设备动作
//
//  ★ 码表来源：2026-12-08 用 --irdump 在板上实测（HX1838，gpio22）
//    实测确认：3→0x0C、4→0x18、6→0x08、7→0x1C、8→0x5A，与经典
//    Car MP3 21 键遥控的 NEC 表逐条吻合；商家给的 WAVGAT 表与实物
//    不符（实物外壳印的就是 Car MP3），以实测为准。
//    NEC 帧 = addr(00) + ~addr(FF) + cmd + ~cmd，cmd 取第 16~23 位。
// ------------------------------------------------------------------
void dispatchIr(quint32 code)
{
    const quint8 cmd = static_cast<quint8>((code >> 16) & 0xFF);
    LogUtil::info("红外", QStringLiteral("收到 NEC code=0x%1 cmd=0x%2")
                  .arg(code, 8, 16, QChar('0')).arg(cmd, 2, 16, QChar('0')));

    SensorBus* bus = SensorBus::instance();
    if (!bus || !bus->isReady())
        return;

    // 执行器当前状态（红外是"翻转"语义，必须记住上一次）
    static bool ledOn = false, fanOn = false, relay1On = false, relay2On = false;

    auto applyLed    = [bus](bool on) { bus->setPin(SensorBus::PinLed, on); };
    auto applyFan    = [bus](bool on) { bus->setPin(SensorBus::PinFan, on); };
    auto applyRelay1 = [bus](bool on) { bus->setPin(SensorBus::PinRelay1, on); };
    auto applyRelay2 = [bus](bool on) { bus->setPin(SensorBus::PinRelay2, on); };

    switch (cmd) {
    // ---- 数字键 0~9 ----
    //  码值为 2026-12-08 板上实测（键 1、2 各连按三次复核一致）。
    //  注意：与网上流传的 Car MP3 表不同 —— 那只表里 1=0x19、2=0x0D，
    //  而这只遥控器实测是 1=0x0C、2=0x18，以实测为准。
    case 0x16:   // 0  全部复位
        ledOn = fanOn = relay1On = relay2On = false;
        applyLed(false); applyFan(false); applyRelay1(false); applyRelay2(false);
        LogUtil::info("红外", QStringLiteral("键0 → 全部复位（LED/风扇/两路继电器）"));
        break;

    case 0x0C:   // 1  LED 开关
        ledOn = !ledOn;
        applyLed(ledOn);
        LogUtil::info("红外", QStringLiteral("键1 → LED %1").arg(ledOn ? "开" : "关"));
        break;

    case 0x18:   // 2  风扇开关（继电器 T1）
        fanOn = !fanOn;
        applyFan(fanOn);
        LogUtil::info("红外", QStringLiteral("键2 → 风扇 %1").arg(fanOn ? "开" : "关"));
        break;

    case 0x5E:   // 3  蜂鸣器短鸣 300ms（用户手动开着蜂鸣器时不要抢）
        if (DataSource::instance()->isManualBuzzerOn())
            break;
        bus->setPin(SensorBus::PinBuzzer, false);
        QTimer::singleShot(300, [bus] { bus->setPin(SensorBus::PinBuzzer, true); });
        LogUtil::info("红外", QStringLiteral("键3 → 蜂鸣器短鸣"));
        break;

    case 0x08:   // 4  舵机 0°/90° 往返
        bus->servoToggle();
        LogUtil::info("红外", QStringLiteral("键4 → 舵机翻转"));
        break;

    case 0x1C:   // 5  继电器1（最左）
        relay1On = !relay1On;
        applyRelay1(relay1On);
        LogUtil::info("红外", QStringLiteral("键5 → 继电器1 %1").arg(relay1On ? "吸合" : "断开"));
        break;

    case 0x5A:   // 6  继电器2（中）
        relay2On = !relay2On;
        applyRelay2(relay2On);
        LogUtil::info("红外", QStringLiteral("键6 → 继电器2 %1").arg(relay2On ? "吸合" : "断开"));
        break;

    case 0x42: { // 7  布防 / 撤防（走 DataSource::setArm，界面才能同步刷新）
        const bool arm = !SettingUtil::getBool("arm.enable", false);
        DataSource::instance()->setArm(arm);
        LogUtil::info("红外", QStringLiteral("键7 → %1").arg(arm ? "布防开" : "布防关"));
        break;
    }

    case 0x52:   // 8  一键全开
        ledOn = fanOn = relay1On = relay2On = true;
        applyLed(true); applyFan(true); applyRelay1(true); applyRelay2(true);
        LogUtil::info("红外", QStringLiteral("键8 → 一键全开（LED/风扇/两路继电器）"));
        break;

    case 0x4A: { // 9  数码管刷温湿度
        // DHT11 要求两次读取间隔 >=2s，按太勤会读失败；
        // 失败就用采集线程最近一次的有效值，别让数码管空着。
        int t = 0, h = 0;
        if (bus->readDht11(&t, &h)) {
            bus->tm1637ShowTh(t, h);
            LogUtil::info("红外", QStringLiteral("键9 → 数码管刷新 %1℃ / %2%").arg(t).arg(h));
        } else {
            const SensorSample s = SensorHub::instance()->lastSample();
            if (s.validDht) {
                bus->tm1637ShowTh(s.tempC, s.humidity);
                LogUtil::info("红外", QStringLiteral("键9 → 数码管用缓存值 %1℃ / %2%")
                              .arg(s.tempC).arg(s.humidity));
            } else {
                LogUtil::info("红外", QStringLiteral("键9 → 还没有可用的温湿度数据"));
            }
        }
        break;
    }

    default:
        LogUtil::info("红外", QStringLiteral("未映射 cmd=0x%1（只记录）")
                      .arg(cmd, 2, 16, QChar('0')));
        break;
    }
}

} // namespace

// 离屏截图（--screenshot 参数触发，用于验收各页面渲染效果）
static void screenshotPages()
{
    AppContext::instance()->setSession(1, "admin", "管理员", "admin");

    // ★ 先把数据源起来再截图：否则 PC 端截出来全是 "--"，看不出
    //   "远程同步到底有没有把数据送进界面"这件事。
    //   等 3 秒：够连上板端（局域网 <10ms）、拉完差量、收到 2~3 帧推送。
    DataSource::instance()->start();
    {
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 3000) {
            QApplication::processEvents();
            QThread::msleep(50);
        }
    }
    qInfo().noquote() << QStringLiteral("数据源：%1（%2）")
                         .arg(DataSource::instance()->sourceText())
                         .arg(DataSource::instance()->statusText());

    QDir().mkpath(QStringLiteral("shots"));
    struct Page { QString name; QWidget* w; };
    const QList<Page> pages = {
        { "1_dashboard", new DashboardView() },
        { "2_monitor",   new MonitorView() },
        { "3_playback",  new PlaybackView() },
        { "4_alarm",     new AlarmView() },
        { "5_env",       new EnvView() },
        { "6_voice",     new VoiceView() },
        { "7_setting",   new SettingView() },
    };
    for (const Page& p : pages) {
        p.w->resize(1080, 740);
        p.w->show();
        QApplication::processEvents();
        const QString path = QStringLiteral("shots/") + p.name + QStringLiteral(".png");
        p.w->grab().save(path);
        qInfo() << "截图:" << path;
        // 调试：SMARTHOME_RANGESHOT=1 时抓一张"时段删"遮罩框（否则只能手点才看得到）
        if (qEnvironmentVariableIsSet("SMARTHOME_RANGESHOT")
            && (p.name == QLatin1String("3_playback") || p.name == QLatin1String("4_alarm"))) {
            QMetaObject::invokeMethod(p.w, "onDeleteRange");
            QApplication::processEvents();
            p.w->grab().save(QStringLiteral("shots/%1_range.png").arg(p.name));
        }
        p.w->hide();
    }
    // 主窗口整屏
    MainWin win;
    win.applySession();
    win.resize(1280, 800);
    win.show();
    QApplication::processEvents();
    win.grab().save(QStringLiteral("shots/0_mainwin.png"));
    qInfo() << "截图: shots/0_mainwin.png";
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("SmartHomeMonitor"));
    app.setOrganizationName(QStringLiteral("iMX6ULL"));

    // 嵌入式小屏（<800px）把全局默认字体调小，桌面不生效
    if (ScreenFit::isSmallScreen()) {
        QFont smallFont = app.font();
        smallFont.setPointSizeF(8);
        app.setFont(smallFont);
    }

    // ---- 1. 加载全局样式 ----
    QFile qss(QStringLiteral(":/index.qss"));
    if (qss.open(QIODevice::ReadOnly)) {
        app.setStyleSheet(QString::fromUtf8(qss.readAll()));
        qss.close();
    } else {
        qWarning() << "加载 index.qss 失败";
    }

    // ---- 2. 打开数据库 ----
    MySqlite* db = MySqlite::getInstance(Global::dbFileName());
    if (!db || !db->isOpen()) {
        qCritical() << "数据库打开失败：" << (db ? db->lastError() : "未知");
        LogUtil::error("系统", QStringLiteral("数据库打开失败"));
        return 1;
    }

    // ---- 2.5 t_face 运行时补建（人脸采集/识别动态写这张表，老库无此表，幂等迁移）----
    db->exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS t_face ("
        " account TEXT PRIMARY KEY,"
        " label   INTEGER UNIQUE )"));

    // ---- 2.6 报警阈值默认键（老库缺 t_setting 行时补上；sqlite3 CLI 板端可能没装）----
    db->exec(QStringLiteral("INSERT OR IGNORE INTO t_setting(key,value) VALUES('alarm.smoke.v','1.80')"));
    db->exec(QStringLiteral("INSERT OR IGNORE INTO t_setting(key,value) VALUES('alarm.flame.v','1.50')"));
    db->exec(QStringLiteral("INSERT OR IGNORE INTO t_setting(key,value) VALUES('alarm.rain.v','1.50')"));
    db->exec(QStringLiteral("INSERT OR IGNORE INTO t_setting(key,value) VALUES('alarm.buzzer.enable','1')"));
    db->exec(QStringLiteral("INSERT OR IGNORE INTO t_setting(key,value) VALUES('alarm.relay.enable','0')"));
    // ★ 同步地址/端口不再塞进 t_setting（见 core/netconfig.h）：
    //   真相源是 config/network.ini，t_setting 只是界面改值时同步写的镜像。
    //   如果这里继续写死 '192.168.14.99'，用户把 ini 改成 host=auto 会被
    //   这个旧值盖掉，现象是"改了配置文件没反应"，极难查。
    //   老库升级上来时由 NetConfig::ensureIni() 把旧地址迁移成 fallbackHost。
    NetConfig::ensureIni();

    // 报警阈值镜像一份给采集线程（OLED 状态页要显示"是否超阈值"，
    // 而 SettingUtil 的 QMap 缓存不能跨线程读，见 sensorhub.h 的说明）
    SensorHub::setThresholds(SettingUtil::getDouble(QStringLiteral("alarm.smoke.v"), 1.80),
                            SettingUtil::getDouble(QStringLiteral("alarm.flame.v"), 1.50),
                            SettingUtil::getDouble(QStringLiteral("alarm.rain.v"),  1.50));

    // ---- 3. 启动自检 ----
    const DbInit::Report rep = DbInit::check(Global::dbFileName());
    qInfo().noquote() << rep.detail();
    if (!rep.allOk) {
        LogUtil::error("系统", QStringLiteral("数据库自检失败：%1").arg(rep.summary()));
    }

    // ---- 离屏截图模式（验收用）----
    if (app.arguments().contains(QStringLiteral("--screenshot"))) {
        screenshotPages();
        return 0;
    }

    // ---- 调试：打印报警表内容（--dumpalarm）----
    if (app.arguments().contains(QStringLiteral("--dumpalarm"))) {
        AlarmController* ac = AlarmController::instance();
        const QList<AlarmRow> rows = ac->alarms(QString(), -1, 50);
        qInfo() << "报警总数:" << rows.size();
        for (const AlarmRow& a : rows)
            qInfo() << "  id=" << a.id << "type=" << a.type << "status=" << a.status
                    << "time=" << a.createTime << "detail=" << a.detail;
        return 0;
    }

    // ---- 调试：插入测试录像记录（--seedrecords，让回放页有数据）----
    if (app.arguments().contains(QStringLiteral("--seedrecords"))) {
        RecordModel rm;
        rm.add(1, QStringLiteral("/mnt/nas/record/test_ch1.mp4"),
               QStringLiteral("2026-12-06 20:00:00"), QStringLiteral("2026-12-06 20:00:30"), 388266);
        rm.add(2, QStringLiteral("/mnt/nas/record/test_ch2.mp4"),
               QStringLiteral("2026-12-06 20:05:00"), QStringLiteral("2026-12-06 20:05:20"), 173377);
        qInfo() << "测试录像记录已插入";
        return 0;
    }

    // ---- 调试：网络配置解析（--netinfo）----
    //  板端跑：看自己监听哪个端口、本机对外 IP 是多少
    //  PC 端跑：看 host=auto 到底解析成了哪个地址、走的是"配置"还是"广播发现"
    //  这是"局域网变了"最直接的排查入口，比猜强。
    if (app.arguments().contains(QStringLiteral("--netinfo"))) {
        NetConfig::ensureIni();
        const QString cfgHost = NetConfig::host();
        const NetConfig::Endpoint ep = NetConfig::resolve(1500);
        // ★ 用 QTextStream + 纯英文标签：
        //   ① qInfo 在 Windows GUI 子系统里走 OutputDebugString，重定向抓不到；
        //   ② 中文标签在 Windows 控制台（GBK）与 Linux（UTF-8）之间必然有一端乱码，
        //      排障工具的输出不该被编码问题干扰，所以标签用 ASCII。
        QTextStream out(stdout);
        out << "ini        : " << NetConfig::iniPath() << '\n';
        out << "host config: " << cfgHost
            << (ep.autoHost ? QStringLiteral("  (auto)") : QString()) << '\n';
        out << "resolved   : " << ep.host << ':' << ep.port << '\n';
        out << "source     : " << ep.source << '\n';
        out << "listenPort : " << NetConfig::listenPort() << '\n';
        out << "discovery  : " << (NetConfig::autoDiscover() ? "on" : "off")
            << "   udp " << Sync::DiscoveryPort << '\n';
        out << "fallback   : " << NetConfig::fallbackHost() << '\n';
        out << "localIp    : " << NetConfig::localIp(ep.host) << '\n';
        out.flush();
        return 0;
    }

    // ---- 调试：存储落点自检（--storage）----
    //  回答一个问题：这段录像到底会写到哪儿？
    //    板端跑 → 应该是 nas（/mnt/nas，文件其实在 PC 上）；没挂上会显示 usb / local
    //    PC  端跑 → 看 nasLocal 映射对不对（回放要把 /mnt/nas/... 换成本机路径）
    //  同时真写 64KB 探针并回读，确认"能写、能读回"，不是只看目录存在。
    if (app.arguments().contains(QStringLiteral("--storage"))) {
        QTextStream out(stdout);
        QString report;
        const bool ok = StoragePath::selfTest(&report);
        out << report << '\n';
        out.flush();
        return ok ? 0 : 3;
    }

    // ---- 调试：录像落盘验证（--recordtest）----
    //  一条命令回答"录像是不是真的写到 PC 上了"：
    //    取 StoragePath::recordDir()（应等于 /mnt/nas/record）
    //    → 摄像头采集 → 录 6 秒 → 打印文件路径/大小
    //  跑完在 PC 上 D:\Graduation_project\SmartHomeData\record 里应该能看到同名 .mkv，双击就能播。
    if (app.arguments().contains(QStringLiteral("--recordtest"))) {
        QTextStream out(stdout);
        const QString dir = StoragePath::recordDir();
        StoragePath::ensureDirs();
        const QString dev = QStringLiteral("/dev/video0");
        out << "recordDir  : " << dir << '\n';
        out << "device     : " << dev << '\n';
        out.flush();

        SurveillanceThread t(1, dev, dir, 5, QStringLiteral("local"));
        QString filePath, startTs, endTs;
        QObject::connect(&t, &SurveillanceThread::fileCreated,
                         [&filePath, &startTs, &endTs](int, const QString& p,
                                                       const QString& s, const QString& e) {
            filePath = p; startTs = s; endTs = e;
        });

        t.start();
        QThread::msleep(2000);            // 先让采集跑起来（run() 内部 initDecode）
        if (t.failed()) {
            out << "init failed: " << t.errorString() << '\n';
            out.flush();
            t.stop(); t.wait(3000);
            return 4;
        }
        t.startRecord();
        QThread::msleep(6000);            // 录 6 秒
        t.stopRecord();
        QThread::msleep(1000);
        t.stop();
        t.wait(5000);

        const QFileInfo fi(filePath);
        out << "file       : " << filePath << '\n';
        out << "start/end  : " << startTs << " / " << endTs << '\n';
        out << "size       : " << fi.size() << " bytes\n";
        out << "exists     : " << (fi.exists() ? "yes" : "NO") << '\n';
        const bool onNas = filePath.startsWith(StoragePath::nasRoot());
        out << "onNas      : " << (onNas ? "yes (直写 PC，未落 eMMC)" : "NO (写到本地了)") << '\n';
        out << "pcHandle   : " << StoragePath::localize(filePath) << '\n';
        out.flush();
        return (fi.exists() && fi.size() > 1024) ? 0 : 5;
    }

    // ---- 调试：音频链路自检（--audiotest，P3）----
    //  不靠耳朵听：probe 设备 → 录 2 秒 → 回放，全程打印字节数与设备名。
    if (app.arguments().contains(QStringLiteral("--audiotest"))) {
        QTextStream out(stdout);
        AudioLink* al = AudioLink::instance();
        al->probe();
        out << "recordDev  : " << (al->recordDev().isEmpty() ? QStringLiteral("(none)") : al->recordDev()) << '\n';
        out << "playDev    : " << (al->playDev().isEmpty() ? QStringLiteral("(none)") : al->playDev()) << '\n';
        out << "available  : " << (al->available() ? QStringLiteral("yes") : QStringLiteral("NO")) << '\n';
        if (!al->available()) {
            out << "error      : " << al->lastError() << '\n';
            out.flush();
            return 6;
        }

        QByteArray buf;
        QEventLoop loop;
        QObject::connect(al, &AudioLink::recordChunk,
                         [&buf](const QByteArray& c) { buf.append(c); });
        QObject::connect(al, &AudioLink::recordStopped,
                         [&buf, &loop](const QByteArray& all) { buf = all; loop.quit(); });
        if (!al->startRecord()) {
            out << "error      : " << al->lastError() << '\n';
            out.flush();
            return 7;
        }
        QTimer::singleShot(2000, al, &AudioLink::stopRecord);
        loop.exec();                          // 等 recordStopped

        out << "recorded   : " << buf.size() << " bytes ("
            << (buf.size() / 32000.0) << "s @16k mono s16)\n";
        if (buf.size() < 3200) {
            out << "result     : 录音字节太少，可能麦克风无声或设备不对\n";
            out.flush();
            return 8;
        }

        QEventLoop playLoop;
        QObject::connect(al, &AudioLink::playFinished, &playLoop, &QEventLoop::quit);
        if (!al->playPcm(buf, 16000)) {
            out << "error      : " << al->lastError() << '\n';
            out.flush();
            return 9;
        }
        playLoop.exec();                      // 等播完
        out << "played     : ok\n";
        out << "result     : PASS\n";
        out.flush();
        return 0;
    }

    // ---- 调试：回放链路自检（--playtest <文件路径|记录id>）----
    //  不靠眼睛看屏幕：直接拉 PlaybackThread 跑 3 秒，打印 解出帧数 / 时长 / 错误。
    //  参数既可以是 mkv 路径，也可以是 t_record 的 id（自动按 localize 规则取路径）。
    //  用来分别证明：板端能从 /mnt/nas 读、PC 端能从共享目录读。
    {
        const int idx = app.arguments().indexOf(QStringLiteral("--playtest"));
        if (idx >= 0 && idx + 1 < app.arguments().size()) {
            QTextStream out(stdout);
            const QString arg = app.arguments().at(idx + 1);

            QString path = arg;
            bool isId = false;
            const int rid = arg.toInt(&isId);
            if (isId && rid > 0) {
                for (const RecordRow& r : RecordModel().list(0, 200)) {
                    if (r.id == rid) { path = r.path; break; }
                }
                out << "record    : #" << rid << '\n';
            }
            const QString local = StoragePath::localize(path);
            out << "recorded  : " << path << '\n';
            out << "playPath  : " << local << '\n';
            out << "exists    : " << (QFileInfo::exists(local) ? "yes" : "NO") << '\n';
            out.flush();

            PlaybackThread t;
            int frames = 0;
            double dur = 0, lastSec = 0;
            QString errText;
            QObject::connect(&t, &PlaybackThread::frameReady,
                             [&frames, &lastSec](const QImage&, double s) { ++frames; lastSec = s; });
            QObject::connect(&t, &PlaybackThread::durationReady,
                             [&dur](double d) { dur = d; });
            QObject::connect(&t, &PlaybackThread::errorOccurred,
                             [&errText](const QString& m) { errText = m; });

            t.play(local);
            for (int i = 0; i < 30 && frames == 0 && errText.isEmpty(); ++i)
                QThread::msleep(100);          // 最多等 3 秒出第一帧
            QThread::msleep(1500);             // 再跑 1.5 秒看是否持续出帧
            t.stop();
            t.wait(4000);

            out << "duration  : " << dur << " s\n";
            out << "frames    : " << frames << '\n';
            out << "lastSec   : " << lastSec << '\n';
            out << "error     : " << (errText.isEmpty() ? QStringLiteral("(none)") : errText) << '\n';
            out << "RESULT    : " << ((frames > 0 && errText.isEmpty()) ? "PASS" : "FAIL") << '\n';
            out.flush();
            return (frames > 0 && errText.isEmpty()) ? 0 : 6;
        }
    }

    // ---- 调试：OLED 点亮自检（--oledtest）----
    //  独立于主界面的最小验证：初始化 → 填图 → 逐行写一行字。
    //  屏亮不亮、字对不对，一眼就能看出来，不用进主界面等采集。
    if (app.arguments().contains(QStringLiteral("--oledtest"))) {
        SensorBus* bus = SensorBus::instance();
        QTextStream out(stdout);
#if defined(Q_OS_WIN)
        out.setCodec(QTextCodec::codecForLocale());
#endif
        if (!bus->init()) {
            out << "SensorBus init failed: " << bus->lastError() << '\n';
            out.flush();
            return 1;
        }
        if (!bus->oledInit()) {
            out << "OLED 0x3C no ACK -- check VCC(3V3)/GND/SCK(CN3p29)/SDA(CN3p31)\n";
            out.flush();
            return 2;
        }
        QStringList lines;
        lines << QStringLiteral("SMARTHOME OLED TEST")
              << QStringLiteral("ADDR 0x3C  OK")
              << QStringLiteral("SCL CN3p29  SDA p31")
              << QStringLiteral("IP %1").arg(NetConfig::localIp())
              << QStringLiteral("0123456789 A-Z")
              << QStringLiteral("abcdefghijklmnop");
        bus->oledShowLines(lines);
        out << "OLED refreshed: 8 lines x 21 chars -- look at the panel\n";
        out.flush();
        return 0;
    }

    // ---- 调试：红外解码（--irdump，按遥控器打印 NEC 原码，Ctrl+C 退出）----
    if (app.arguments().contains(QStringLiteral("--irdump"))) {
        SensorBus::instance()->init();
        qInfo() << "红外解码模式：按遥控器按键，Ctrl+C 退出";
        for (;;) {
            quint32 code = 0;
            if (SensorBus::instance()->readIrNec(&code)) {
                const quint8 cmd = static_cast<quint8>((code >> 16) & 0xFF);
                qInfo() << "IR code=0x" << QString::number(code, 16).rightJustified(8, '0')
                        << " cmd=0x" << QString::number(cmd, 16).rightJustified(2, '0');
            }
        }
    }

    // ---- 真机小屏逐页截图模式（--pageshot，linuxfb 下遍历 7 页）----
    if (app.arguments().contains(QStringLiteral("--pageshot"))) {
        AppContext::instance()->setSession(1, "admin", "管理员", "admin");
        // ★ 数据源也起来，否则环境页全是"──"，截图看不出真实数据
        //   （板端=本机采集，PC 端=连板子同步，同一个调用）
        DataSource::instance()->start();
        // 报警判定只在本机模式接（PC 端不判定，板端判定后同步过来）
        if (!DataSource::instance()->isRemote()) {
            QObject::connect(SensorHub::instance(), &SensorHub::sampleReady,
                             AlarmController::instance(), &AlarmController::evaluate,
                             Qt::QueuedConnection);
            QObject::connect(AlarmController::instance(), &AlarmController::newAlarm,
                             SyncServer::instance(), &SyncServer::onNewAlarm);
        }
        MainWin win;
        win.applySession();
        win.resize(1280, 800);
        ScreenFit::fitWindow(&win);
        win.show();
        QApplication::processEvents();
        // 等两轮完整采集：DHT11 要 2s 一次，ADS 1s，超声波 600ms，取 5s 保证都到过
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 5000) {
            QApplication::processEvents();
            QThread::msleep(50);
        }
        QDir().mkpath(QStringLiteral("shots"));
        win.grab().save(QStringLiteral("shots/p0_main.png"));

        QStackedWidget* sw = win.findChild<QStackedWidget*>(QStringLiteral("stackedWidget"));
        const QStringList names = {
            "dashboard", "monitor", "playback", "alarm", "env", "voice", "setting"
        };
        if (sw) {
            for (int i = 0; i < sw->count() && i < names.size(); ++i) {
                sw->setCurrentIndex(i);
                QApplication::processEvents();
                win.grab().save(QStringLiteral("shots/p%1_%2.png").arg(i + 1).arg(names[i]));
                qInfo() << "页面截图: p" << (i + 1) << names[i];

                // 调试用：SMARTHOME_RANGESHOT=1 时顺带把"时段删"遮罩框也抓一张，
                // 否则这个对话框只能靠手点才能看到，没法在无人值守时验证小屏布局。
                if (qEnvironmentVariableIsSet("SMARTHOME_RANGESHOT")
                    && (names[i] == QLatin1String("alarm")
                        || names[i] == QLatin1String("playback"))) {
                    QMetaObject::invokeMethod(sw->widget(i), "onDeleteRange");
                    QApplication::processEvents();
                    win.grab().save(QStringLiteral("shots/p%1_%2_range.png").arg(i + 1).arg(names[i]));
                    qInfo() << "时段删截图:" << names[i];
                }
            }
        }
        return 0;
    }

    // ---- 上电即把执行器拉到安全态 ----
    // ★ 曾经把这一步放在「登录成功」回调里，结果程序停在登录页时所有输出脚
    //   还是悬空态：蜂鸣器 pad 板载下拉 → 被拉低一直响；风扇 pad 上拉 → 一直转；
    //   数码管没有时钟 → 不亮。三个症状同一个根因。
    //   现在只要进程起来就先把引脚初始化成静音/停转，登录与采集都不影响它。
    if (SensorBus::instance()->init())
        LogUtil::info("传感器", QStringLiteral("引脚已初始化到安全态（登录前）"));
    else
        LogUtil::warn("传感器", QStringLiteral("引脚初始化失败：%1")
                                 .arg(SensorBus::instance()->lastError()));

    // ---- 3.6 数据源开机即启动（不等登录）----
    // ★ 为什么不放在「登录成功」回调里（原来就是那样，是个坑）：
    //   板子是会常驻的监控终端。服务重启后如果停在登录页，SyncServer 就没监听，
    //   PC 端永远连不上、永远看不到实时数据 —— 用户会直接判定"同步功能没做"。
    //   采集与同步都不依赖会话：登录只决定"谁能看这个界面"，不决定"设备是否在工作"。
    //   同一段代码在 PC 上跑就是"开机即连板端"，登录前就已经在收数据了。
    {
        DataSource* ds = DataSource::instance();
        ds->start();

        if (!ds->isRemote()) {
            // 板端：采集样本 → 报警判定（跨线程 queued，落库仍在 GUI 线程）
            QObject::connect(SensorHub::instance(), &SensorHub::sampleReady,
                             AlarmController::instance(), &AlarmController::evaluate,
                             Qt::QueuedConnection);
            // 新报警 → 立刻推给已连上的 PC 端（不用等下一轮增量拉取）
            QObject::connect(AlarmController::instance(), &AlarmController::newAlarm,
                             SyncServer::instance(), &SyncServer::onNewAlarm);
        }
        // 红外键 → 设备动作（遥控器远程控制）。只有板端会真的收到红外。
        QObject::connect(ds, &DataSource::irKeyReceived,
                         [](quint32 code) { dispatchIr(code); });

        // P3：PC 端（远程模式）启动语音引擎，把识别/回复/状态转给本地语音页。
        //   板端没有 AI 推理能力，不启动；板端语音页靠 CHAT 回传刷新。
        //   ★ 先 connect 再 start：start() 里失败要 emit 错误状态给语音页，
        //     顺序反了这条错误就丢了（界面会静默卡住）。
        if (ds->isRemote()) {
            QObject::connect(SpeechEngine::instance(), &SpeechEngine::chatUpdate,
                             ds, &DataSource::chatUpdate);
            SpeechEngine::instance()->start();
        }

        // P4：板端 ↔ ESP-01S 串口桥接（小程序走 EMQX 遥控）。
        //   PC 端不接 ESP，只在板端启动。串口被打不开时只记录，不影响本机功能。
        if (!ds->isRemote())
            MqttBridge::instance()->start();
    }

    // ---- 3.5 NAS 掉线自动重挂（DESIGN §3.6）----
    //   为什么需要：NFS 是 soft 挂载，PC 休眠/网线松一下/服务端重启都会让挂载点
    //   进 EIO 状态（表现为"录像突然都写到本机了"）。这里每 60 秒看一次，
    //   没挂上就调脚本重挂 —— 只在没挂时动手，挂好了完全无感。
    //   脚本自己带 ping 预检和 3 次重试，PC 没开机时会秒退，不拖累主线程。
#if defined(Q_OS_LINUX)
    QTimer* nasWatch = new QTimer(&app);
    nasWatch->setInterval(60000);
    QObject::connect(nasWatch, &QTimer::timeout, []() {
        // ★ 不能只看 /proc/mounts（2026-12-08 修）
        //   WinNFSd 空闲久了 TCP 连接会被回收：挂载点还在、proc 里看着正常，
        //   但任何读操作都要卡到内核超时才返回 EIO。用户看到的现象就是
        //   "列表里明明有这条录像，点播放却一直没画面"。
        //   所以每轮做一次**带 5 秒超时的真实读目录**，失败就连 umount 一起重挂。
        static bool probing = false;             // 上一轮没结束就别叠加
        if (probing)
            return;

        const QString sh = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("net/nas-mount.sh"));
        if (!QFile::exists(sh))
            return;

        if (StoragePath::current().kind != QLatin1String("nas")) {
            QProcess::startDetached(sh, QStringList() << QStringLiteral("--quiet"));
            return;
        }

        probing = true;
        QProcess* p = new QProcess();
        p->setProgram(QStringLiteral("timeout"));
        p->setArguments(QStringList() << QStringLiteral("5")
                                      << QStringLiteral("ls")
                                      << StoragePath::recordDir());
        QObject::connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         [p, sh](int code, QProcess::ExitStatus) {
            probing = false;
            if (code != 0) {
                LogUtil::warn("存储", QStringLiteral("NAS 无响应（rc=%1），强制重挂").arg(code));
                QProcess::startDetached(QStringLiteral("sh"),
                    QStringList() << QStringLiteral("-c")
                                  << (QStringLiteral("timeout 20 umount -f -l /mnt/nas 2>/dev/null; ")
                                      + sh + QStringLiteral(" --quiet")));
            }
            p->deleteLater();
        });
        p->start();
    });
    nasWatch->start();
#endif

    // ---- 4. 登录 → 主窗口 ----
#ifdef Q_OS_WIN
    // PC 端：把 WinNFSd 交给程序看护。
    //   板端录像直写 PC 共享目录（/mnt/nas）依赖它；以前靠 start-nfs.bat 的
    //   最小化窗口，被关掉就脱挂 → 录像落 eMMC、PC 回放全部"文件缺失"（实测三次）。
    //   现在程序开着 NFS 就在，30 秒自愈一次；程序退出时随之停止。
    NfsLauncher::instance()->start();
#endif

    LoginWin login;
    login.show();

    MainWin* win = nullptr;

    // 确保主窗口已构造（构造要建 7 个页面，板端冷启动要 3~5 秒）。
    // ★ 首次登录点"确定"会卡死几秒，就是这一下同步构造造成的；
    //   再次登录不卡是因为 win 已经缓存在内存里。
    auto ensureMainWin = [&]() -> MainWin* {
        if (!win) {
            win = new MainWin();
            QObject::connect(win, &MainWin::logoutRequested, [&]() {
                AppContext::instance()->clear();
                win->hide();
                login.show();
            });
        }
        return win;
    };

    // 登录页出图后、用户还在输账号密码的这几秒里，先在后台把主窗口建好，
    // 点"确定"时就只剩 show()，不再有可感的卡顿。
    QTimer::singleShot(800, &app, [ensureMainWin]() { ensureMainWin(); });

    QObject::connect(&login, &LoginWin::loginSuccess, [&](const UserInfo& user) {
        AppContext::instance()->setSession(user.id, user.account, user.name, user.roleCode);
        ensureMainWin()->applySession();
        win->show();
        login.hide();
    });

    const int rc = app.exec();

    // ---- 5. 退出清理 ----
    DataSource::destroy();
    SensorHub::destroy();
    SyncServer::destroy();
    RemoteClient::destroy();
    // 进程退出前把执行器复位到安全态，避免退出后引脚悬空又响/又转
    if (SensorBus::instance()->isReady())
        SensorBus::instance()->applySafeState();
    if (win) {
        win->hide();
    }
    AppContext::destroy();
    MySqlite::destroy();
    return rc;
}
