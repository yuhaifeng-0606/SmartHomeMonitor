#include "ai/speechengine.h"

#include <QProcess>
#include <QTcpSocket>
#include <QTimer>
#include <QCoreApplication>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDateTime>
#include <QUrl>

#include "core/datasource.h"
#include "core/settingutil.h"
#include "core/syncprotocol.h"
#include "core/logutil.h"
#include "model/alarmmodel.h"
#include "net/remoteclient.h"

SpeechEngine* SpeechEngine::m_instance = nullptr;

SpeechEngine* SpeechEngine::instance()
{
    if (!m_instance)
        m_instance = new SpeechEngine();
    return m_instance;
}

void SpeechEngine::destroy()
{
    delete m_instance;
    m_instance = nullptr;
}

SpeechEngine::SpeechEngine() = default;

SpeechEngine::~SpeechEngine()
{
    stop();
}

// ------------------------------------------------------------------
//  启动：拉起 python speechd.py + 连本地 9600
// ------------------------------------------------------------------
void SpeechEngine::start()
{
    if (m_started)
        return;
    m_started = true;

    const QString py = pythonPath();
    const QString sd = speechdPath();
    if (py.isEmpty() || !QFile::exists(sd)) {
        LogUtil::warn("语音", QStringLiteral("找不到 Python 或 speechd.py（py=%1 sd=%2）").arg(py, sd));
        // 透出到语音页：别让用户按了按钮后界面永远卡在"思考中"
        emit chatUpdate(QStringLiteral("state"),
                        QStringLiteral("error:语音引擎未启动，找不到 speechd.py（%1）").arg(sd));
        return;
    }

    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        LogUtil::warn("语音", QStringLiteral("speechd 进程错误：%1").arg(int(e)));
        emit chatUpdate(QStringLiteral("state"),
                        QStringLiteral("error:speechd 进程启动失败（检查 config/ai.ini 的 python 路径）"));
    });
    m_proc->start(py, { sd });
    LogUtil::info("语音", QStringLiteral("已拉起 speechd（%1 %2）").arg(py, sd));

    // 音频流：板端 → 这里 → speechd
    connect(DataSource::instance(), &DataSource::audioChunk,
            this, &SpeechEngine::onAudioChunk, Qt::QueuedConnection);
    connect(DataSource::instance(), &DataSource::audioEnd,
            this, &SpeechEngine::onAudioEnd, Qt::QueuedConnection);

    // 连 9600（python 启动要几秒，重试）
    QTimer* retry = new QTimer(this);
    retry->setInterval(500);
    connect(retry, &QTimer::timeout, this, [this, retry] {
        if (m_ready) { retry->stop(); retry->deleteLater(); return; }
        if (!m_sock) {
            m_sock = new QTcpSocket(this);
            connect(m_sock, &QTcpSocket::readyRead, this, &SpeechEngine::onSocketReadyRead);
            connect(m_sock, &QTcpSocket::disconnected, this, &SpeechEngine::onSocketDisconnected);
            m_sock->connectToHost(QStringLiteral("127.0.0.1"), 9600);
        } else if (m_sock->state() == QAbstractSocket::ConnectedState) {
            m_ready = true;
            LogUtil::info("语音", QStringLiteral("speechd 已连接，语音引擎就绪"));
        }
    });
    retry->start();
}

void SpeechEngine::stop()
{
    m_ready = false;
    if (m_sock) { m_sock->close(); m_sock->deleteLater(); m_sock = nullptr; }
    if (m_proc) { m_proc->terminate(); m_proc->waitForFinished(2000); m_proc->deleteLater(); m_proc = nullptr; }
}

bool SpeechEngine::isReady() const
{
    return m_ready;
}

// ------------------------------------------------------------------
//  音频流上行
// ------------------------------------------------------------------
void SpeechEngine::onAudioChunk(const QByteArray& pcm)
{
    if (!m_ready || pcm.isEmpty())
        return;
    QJsonObject o;
    o.insert(QStringLiteral("op"), QStringLiteral("asr"));
    o.insert(QStringLiteral("data"), QString::fromLatin1(pcm.toBase64()));
    send(o);
}

void SpeechEngine::onAudioEnd()
{
    if (!m_ready) {
        // speechd 没连上：本地直接把界面拉回待机，别让用户干等 12s 超时
        emit chatUpdate(QStringLiteral("state"), QStringLiteral("idle"));
        return;
    }
    QJsonObject o;
    o.insert(QStringLiteral("op"), QStringLiteral("asr-end"));
    send(o);
}

// ------------------------------------------------------------------
//  socket 收发
// ------------------------------------------------------------------
void SpeechEngine::send(const QJsonObject& obj)
{
    if (!m_sock || m_sock->state() != QAbstractSocket::ConnectedState)
        return;
    m_sock->write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    m_sock->write("\n");
}

void SpeechEngine::onSocketReadyRead()
{
    m_buf += m_sock->readAll();
    int nl;
    while ((nl = m_buf.indexOf('\n')) >= 0) {
        const QByteArray line = m_buf.left(nl);
        m_buf.remove(0, nl + 1);
        if (!line.trimmed().isEmpty())
            handleLine(QString::fromUtf8(line));
    }
}

void SpeechEngine::onSocketDisconnected()
{
    m_ready = false;
}

void SpeechEngine::handleLine(const QString& line)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return;
    const QJsonObject o = doc.object();
    const QString ev = o.value(QStringLiteral("ev")).toString();

    if (ev == QLatin1String("asr")) {
        emitText(QStringLiteral("asr"), o.value(QStringLiteral("text")).toString());
    } else if (ev == QLatin1String("reply")) {
        emitText(QStringLiteral("reply"), o.value(QStringLiteral("text")).toString());
    } else if (ev == QLatin1String("state")) {
        emitText(QStringLiteral("state"), o.value(QStringLiteral("text")).toString());
    } else if (ev == QLatin1String("tts")) {
        const QByteArray pcm = QByteArray::fromBase64(o.value(QStringLiteral("data")).toString().toLatin1());
        const int rate = o.value(QStringLiteral("rate")).toInt(22050);
        DataSource::instance()->playTts(pcm, rate);
    } else if (ev == QLatin1String("tool")) {
        handleTool(o.value(QStringLiteral("id")).toString(),
                   o.value(QStringLiteral("name")).toString(),
                   o.value(QStringLiteral("args")).toObject());
    }
}

// 文本/状态：本地语音页 + 回传板端（板端 VoiceView 也要显示同一段对话）
void SpeechEngine::emitText(const QString& type, const QString& text)
{
    emit chatUpdate(type, text);
    if (RemoteClient::instance()->isConnected())
        RemoteClient::instance()->sendChat(type, text);
}

// ------------------------------------------------------------------
//  工具执行（ReAct 的"手"）
// ------------------------------------------------------------------
void SpeechEngine::handleTool(const QString& id, const QString& name, const QJsonObject& args)
{
    QString result;
    if (name == QLatin1String("get_sensor")) {
        const SensorSample s = DataSource::instance()->lastSample();
        result = QStringLiteral("温度%1℃ 湿度%2%% 烟雾%3V 火焰%4V 人体%5 距离%6cm")
                     .arg(s.tempC).arg(s.humidity)
                     .arg(s.smokeV, 0, 'f', 2).arg(s.flameV, 0, 'f', 2)
                     .arg(s.pir ? QStringLiteral("有人") : QStringLiteral("无人"))
                     .arg(s.distanceCm, 0, 'f', 1);
    } else if (name == QLatin1String("set_device")) {
        const int gpio = Sync::pinFromName(args.value(QStringLiteral("device")).toString());
        if (gpio < 0) {
            result = QStringLiteral("未知设备");
        } else {
            const bool on = args.value(QStringLiteral("on")).toBool();
            DataSource::instance()->setPin(gpio, on);
            result = QStringLiteral("已%1%2").arg(on ? QStringLiteral("打开") : QStringLiteral("关闭"),
                     Sync::pinName(gpio));
        }
    } else if (name == QLatin1String("arm")) {
        const bool on = args.value(QStringLiteral("on")).toBool();
        SettingUtil::set(QStringLiteral("arm.enable"), on ? QStringLiteral("1") : QStringLiteral("0"));
        DataSource::instance()->pushSetting(QStringLiteral("arm.enable"), on ? QStringLiteral("1") : QStringLiteral("0"));
        result = on ? QStringLiteral("已布防") : QStringLiteral("已撤防");
    } else if (name == QLatin1String("query_alarm")) {
        AlarmModel model;
        const QList<AlarmRow> rows = model.query(QString(), -1, 5);
        if (rows.isEmpty()) {
            result = QStringLiteral("最近没有报警");
        } else {
            QStringList parts;
            for (int i = 0; i < qMin(3, rows.size()); ++i)
                parts << (rows[i].typeText() + QStringLiteral("：") + rows[i].detail);
            result = parts.join(QStringLiteral("；"));
        }
    } else {
        result = QStringLiteral("不支持的工具：%1").arg(name);
    }

    QJsonObject o;
    o.insert(QStringLiteral("op"), QStringLiteral("tool-result"));
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("text"), result);
    send(o);
}

// ------------------------------------------------------------------
//  路径（config/ai.ini 优先，环境变量次之，再退默认）
// ------------------------------------------------------------------
QString SpeechEngine::pythonPath() const
{
    const QString ini = QStringLiteral("python");
    QFile f(QCoreApplication::applicationDirPath() + QStringLiteral("/config/ai.ini"));
    if (f.open(QIODevice::ReadOnly)) {
        const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
        for (const QString& l : lines) {
            const QString t = l.trimmed();
            if (t.startsWith(QLatin1String("python=")))
                return t.mid(7).trimmed();
        }
    }
    const QByteArray env = qgetenv("SMARTHOME_PYTHON");
    if (!env.isEmpty())
        return QString::fromLocal8Bit(env);
    return QStringLiteral("python");
}

QString SpeechEngine::speechdPath() const
{
    // 默认放在 exe 同目录下的 speechd/speechd.py
    return QCoreApplication::applicationDirPath() + QStringLiteral("/speechd/speechd.py");
}
