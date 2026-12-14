#ifndef SPEECHENGINE_H
#define SPEECHENGINE_H

// ============================================================
//  SpeechEngine —— PC 端语音推理引擎（P3，仅远程模式启用）
//
//  它不自己做 ASR/LLM/TTS，而是：
//    1. QProcess 拉起 Python 服务 tools/speechd/speechd.py（sherpa-onnx + 智谱）
//    2. 本地 TCP 127.0.0.1:9600 与其行式 JSON 通信
//    3. 把板端推来的 PCM 喂给 speechd；把 speechd 的文本/状态/音频桥接回 UI 与板端
//    4. speechd 请求执行工具（查温湿度/开关设备/布防/查报警）时，调现有
//       DataSource / SettingUtil / AlarmModel 去真的执行，结果回填
//
//  为什么"推理放 Python 子进程"而不是 Qt 直接链接 sherpa-onnx：
//    Windows 端 Qt 是 MinGW 编译，而 sherpa-onnx 的预编译库是 MSVC ABI，
//    直接链接有 onnxruntime 的 ABI 地狱；官方 Windows x64 有现成 Python wheel，
//    一条 pip 搞定，把 AI 推理隔离在子进程里，两端各自独立测试、互不影响。
// ============================================================

#include <QObject>
#include <QByteArray>
#include <QString>
#include <QJsonObject>

class QProcess;
class QTcpSocket;

class SpeechEngine : public QObject
{
    Q_OBJECT
public:
    static SpeechEngine* instance();
    static void destroy();

    void start();              // 拉起 python + 连接 9600（幂等）
    void stop();
    bool isReady() const;

signals:
    // 识别文本 / LLM 回复 / 状态，转发给语音页（本地）与板端（CHAT 回传）
    void chatUpdate(const QString& type, const QString& text);

private slots:
    void onAudioChunk(const QByteArray& pcm);
    void onAudioEnd();
    void onSocketReadyRead();
    void onSocketDisconnected();

private:
    SpeechEngine();
    ~SpeechEngine() override;
    SpeechEngine(const SpeechEngine&) = delete;
    SpeechEngine& operator=(const SpeechEngine&) = delete;

    void send(const QJsonObject& obj);
    void handleLine(const QString& line);
    void handleTool(const QString& id, const QString& name, const QJsonObject& args);
    void emitText(const QString& type, const QString& text);

    QString pythonPath() const;
    QString speechdPath() const;

    static SpeechEngine* m_instance;

    QProcess*   m_proc = nullptr;
    QTcpSocket* m_sock = nullptr;
    QByteArray  m_buf;
    bool        m_ready = false;
    bool        m_started = false;
};

#endif // SPEECHENGINE_H
