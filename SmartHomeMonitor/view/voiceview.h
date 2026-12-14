#ifndef VOICEVIEW_H
#define VOICEVIEW_H

// ============================================================
//  VoiceView —— AI 语音管家页（P3）
//
//  状态机：Idle(待机) → Listening(按住说话) → Thinking(ASR/LLM) → Speaking(播报) → Idle
//
//  两端同一份代码：
//    板端：按住说话 → 本机麦克风录音 → 音频经 SyncServer 推给 PC；
//          PC 的对话结果(文本/状态)经 CHAT 命令回传 → 这里刷新。
//    PC 端：按住说话 → 发 REC 让板端录音 → 音频推回 → SpeechEngine 处理
//          → 本地刷新 + 发 CHAT 回板端。
//  页面只依赖 DataSource（门面），不关心自己是哪一端。
// ============================================================

#include <QWidget>
#include <QTimer>

namespace Ui { class VoiceView; }

class VoiceView : public QWidget
{
    Q_OBJECT
public:
    explicit VoiceView(QWidget* parent = nullptr);
    ~VoiceView() override;

private slots:
    void onTalkPressed();                      // 按住：开始录音
    void onTalkReleased();                     // 松开：停止录音
    void onChatUpdate(const QString& type, const QString& text);
    void onThinkTimeout();                     // 思考超时：回待机，防界面卡死

private:
    enum State { Idle, Listening, Thinking, Speaking };
    void setState(State s);
    void appendChat(const QString& line);

    Ui::VoiceView* ui;
    State m_state = Idle;
    QTimer* m_thinkTimer = nullptr;            // 等 AI 回复的超时保护
    bool m_chatStarted = false;                // 首次对话时清掉引导语
};

#endif // VOICEVIEW_H
