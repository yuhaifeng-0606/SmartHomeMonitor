#include "core/audiolink.h"

#include <QProcess>
#include <QRegularExpression>
#include <QFile>
#include <QDir>
#include <QTextStream>
#include <QTimer>

#include "core/logutil.h"
#include "core/settingutil.h"

// ============================================================
//  AudioLink 实现（仅 Linux/板端有意义；Windows 上 probe() 返回 false）
// ============================================================

AudioLink* AudioLink::m_instance = nullptr;

AudioLink* AudioLink::instance()
{
    if (!m_instance)
        m_instance = new AudioLink();
    return m_instance;
}

void AudioLink::destroy()
{
    delete m_instance;
    m_instance = nullptr;
}

AudioLink::AudioLink() = default;

AudioLink::~AudioLink()
{
    stopRecord();
    stopPlay();
}

bool AudioLink::probe()
{
#if defined(Q_OS_UNIX)
    m_recDev.clear();
    m_playDev.clear();
    m_lastError.clear();

    m_recDev  = findDevice(true);
    m_playDev = findDevice(false);

    if (m_recDev.isEmpty())
        m_lastError = QStringLiteral("未找到录音设备（摄像头麦克风）");
    if (m_playDev.isEmpty())
        m_lastError += m_lastError.isEmpty() ? QStringLiteral("未找到放音设备（USB 声卡）")
                                             : QStringLiteral("；未找到放音设备（USB 声卡）");

    if (m_recDev.isEmpty() || m_playDev.isEmpty())
        LogUtil::warn("语音", QStringLiteral("音频设备不完整：rec=%1 play=%2 %3")
                      .arg(m_recDev.isEmpty() ? QStringLiteral("(无)") : m_recDev,
                           m_playDev.isEmpty() ? QStringLiteral("(无)") : m_playDev,
                           m_lastError));

    unbindHidIfNeeded();
    m_probed = true;
    emit stateChanged();
    return available();
#else
    m_probed = true;
    m_lastError = QStringLiteral("Windows 端无音频设备（语音在 PC 端推理，采集在板端）");
    return false;
#endif
}

bool AudioLink::available() const   { return recordReady() && playReady(); }
bool AudioLink::recordReady() const { return !m_recDev.isEmpty(); }
bool AudioLink::playReady() const   { return !m_playDev.isEmpty(); }
QString AudioLink::recordDev() const { return m_recDev; }
QString AudioLink::playDev() const   { return m_playDev; }
QString AudioLink::lastError() const { return m_lastError; }

// ------------------------------------------------------------------
//  findDevice —— 调 arecord -l / aplay -l 按名字找设备
// ------------------------------------------------------------------
QString AudioLink::findDevice(bool capture)
{
    const QString tool = capture ? QStringLiteral("arecord") : QStringLiteral("aplay");
    QProcess p;
    p.start(tool, { QStringLiteral("-l") });
    if (!p.waitForFinished(3000))
        return QString();

    const QString out = QString::fromUtf8(p.readAllStandardOutput())
                      + QString::fromUtf8(p.readAllStandardError());

    // 行形如：card 1: Camera [Web Camera], device 0: USB Audio [USB Audio]
    const QRegularExpression re(QStringLiteral(
        "card\\s+(\\d+)\\s*:\\s*([^\\[]*)\\[([^\\]]*)\\],\\s*device\\s+(\\d+)"));
    QRegularExpressionMatchIterator it = re.globalMatch(out);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString card = m.captured(1);
        const QString dev  = m.captured(4);
        const QString full = m.captured(2) + m.captured(3);

        const bool wantCamera = capture && full.contains(QStringLiteral("Camera"), Qt::CaseInsensitive);
        const bool wantPnP    = !capture && full.contains(QStringLiteral("PnP Sound Device"), Qt::CaseInsensitive);
        if (wantCamera || wantPnP)
            return QStringLiteral("plughw:%1,%2").arg(card).arg(dev);
    }

    // 回退：名字匹配不到就用第一个设备，避免整个语音功能"没反应"却无提示
    QRegularExpressionMatch m0 = re.match(out);
    if (m0.hasMatch())
        return QStringLiteral("plughw:%1,%2").arg(m0.captured(1)).arg(m0.captured(4));
    return QString();
}

// ------------------------------------------------------------------
//  unbindHidIfNeeded —— 解绑 PCM2902 的 HID 端点（音量键干扰录音）
// ------------------------------------------------------------------
void AudioLink::unbindHidIfNeeded()
{
#if defined(Q_OS_UNIX)
    // 遍历 USB 设备，找 idVendor=08bb idProduct=2902 的声卡，解绑其 HID 接口
    QDir dir(QStringLiteral("/sys/bus/usb/devices"));
    const QStringList entries = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& e : entries) {
        QFile vf(dir.filePath(e) + QStringLiteral("/idVendor"));
        QFile pf(dir.filePath(e) + QStringLiteral("/idProduct"));
        if (!vf.open(QIODevice::ReadOnly) || !pf.open(QIODevice::ReadOnly))
            continue;
        const QString v = QString::fromUtf8(vf.readAll()).trimmed();
        const QString p = QString::fromUtf8(pf.readAll()).trimmed();
        if (v != QLatin1String("08bb") || p != QLatin1String("2902"))
            continue;

        // 该设备下的每个接口，若是 HID 就解绑
        QDir ifdir(dir.filePath(e));
        const QStringList ifs = ifdir.entryList(QStringList() << QStringLiteral("*-*:*.*"),
                                                QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString& iface : ifs) {
            QFile cls(dir.filePath(e) + QStringLiteral("/") + iface + QStringLiteral("/bInterfaceClass"));
            if (!cls.open(QIODevice::ReadOnly))
                continue;
            const QString c = QString::fromUtf8(cls.readAll()).trimmed();
            if (c != QLatin1String("03"))      // 03 = HID
                continue;
            QFile ub(QStringLiteral("/sys/bus/usb/drivers/usbhid/unbind"));
            if (ub.open(QIODevice::WriteOnly)) {
                ub.write((iface + QStringLiteral("\n")).toUtf8());
                ub.close();
                LogUtil::info("语音", QStringLiteral("已解绑声卡 HID 端点 %1").arg(iface));
            }
        }
    }
#endif
}

// ------------------------------------------------------------------
//  录音
// ------------------------------------------------------------------
bool AudioLink::startRecord()
{
#if defined(Q_OS_UNIX)
    if (!recordReady()) {
        m_lastError = QStringLiteral("录音设备不可用");
        return false;
    }
    if (m_rec) {
        return false;                       // 已在录音
    }

    m_recBuf.clear();
    m_rec = new QProcess(this);
    connect(m_rec, &QProcess::readyReadStandardOutput, this, [this] {
        const QByteArray chunk = m_rec->readAllStandardOutput();
        if (!chunk.isEmpty()) {
            m_recBuf.append(chunk);
            emit recordChunk(chunk);
        }
    });
    // 异常退出/被终止统一走这里，别让 half-open 状态残留
    connect(m_rec, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) {
        emit recordStopped(m_recBuf);
        m_rec->deleteLater();
        m_rec = nullptr;
        emit stateChanged();
    });

    m_rec->start(QStringLiteral("arecord"),
                 { QStringLiteral("-D"), m_recDev,
                   QStringLiteral("-t"), QStringLiteral("raw"),
                   QStringLiteral("-f"), QStringLiteral("S16_LE"),
                   QStringLiteral("-r"), QStringLiteral("16000"),
                   QStringLiteral("-c"), QStringLiteral("1") });
    if (!m_rec->waitForStarted(3000)) {
        m_lastError = QStringLiteral("arecord 启动失败：%1").arg(m_rec->errorString());
        m_rec->deleteLater();
        m_rec = nullptr;
        return false;
    }
    return true;
#else
    Q_UNUSED(this)
    return false;
#endif
}

void AudioLink::stopRecord()
{
    if (!m_rec) {
        // ★ 没在录音也要通知一次（空包）：PC 端靠 audio-end 收尾，
        //   不发会让界面永远卡在"思考中"（实测：短按/设备忙时就是这现象）。
        emit recordStopped(QByteArray());
        return;
    }
    // terminate 会发 SIGTERM，arecord 正常退出并 flush，finished 里再清空
    m_rec->terminate();
    if (!m_rec->waitForFinished(2000)) {
        m_rec->kill();
        m_rec->waitForFinished(1000);
    }
}

bool AudioLink::isRecording() const
{
    return m_rec != nullptr;
}

// ------------------------------------------------------------------
//  放音
// ------------------------------------------------------------------
bool AudioLink::playPcm(const QByteArray& pcm, int sampleRate)
{
#if defined(Q_OS_UNIX)
    if (!playReady()) {
        m_lastError = QStringLiteral("放音设备不可用");
        return false;
    }
    if (pcm.isEmpty())
        return false;
    stopPlay();                              // 打断上一次未播完的

    m_play = new QProcess(this);
    connect(m_play, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) {
        emit playFinished();
        m_play->deleteLater();
        m_play = nullptr;
        emit stateChanged();
    });

    m_play->start(QStringLiteral("aplay"),
                  { QStringLiteral("-D"), m_playDev,
                    QStringLiteral("-t"), QStringLiteral("raw"),
                    QStringLiteral("-f"), QStringLiteral("S16_LE"),
                    QStringLiteral("-r"), QString::number(sampleRate),
                    QStringLiteral("-c"), QStringLiteral("1") });
    if (!m_play->waitForStarted(3000)) {
        m_lastError = QStringLiteral("aplay 启动失败：%1").arg(m_play->errorString());
        m_play->deleteLater();
        m_play = nullptr;
        return false;
    }
    // 软件音量：按百分比缩放 s16 样本。
    //   USB PnP 声卡的 mixer 只有一个开关（没有音量级），而且 card 号会变，
    //   直接在数据上缩放最稳，也不依赖具体声卡。
    QByteArray out = pcm;
    const int vol = qBound(0, SettingUtil::getInt(QStringLiteral("voice.tts.volume"), 100), 100);
    if (vol < 100) {
        qint16* s = reinterpret_cast<qint16*>(out.data());
        const int n = out.size() / 2;
        for (int i = 0; i < n; ++i)
            s[i] = qint16(qint32(s[i]) * vol / 100);
    }
    m_play->write(out);
    m_play->closeWriteChannel();             // 写完数据，等它自然播完退出
    return true;
#else
    Q_UNUSED(pcm)
    Q_UNUSED(sampleRate)
    return false;
#endif
}

void AudioLink::stopPlay()
{
    if (!m_play)
        return;
    m_play->terminate();
    m_play->waitForFinished(1500);
}

bool AudioLink::isPlaying() const
{
    return m_play != nullptr;
}
