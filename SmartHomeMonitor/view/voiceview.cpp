#include "voiceview.h"
#include "ui_voiceview.h"

#include <QPushButton>
#include <QCheckBox>
#include <QSlider>
#include <QScroller>
#include <QTextCursor>

#include "core/datasource.h"
#include "core/settingutil.h"
#include "core/logutil.h"

VoiceView::VoiceView(QWidget* parent)
    : QWidget(parent), ui(new Ui::VoiceView)
{
    ui->setupUi(this);

    DataSource* ds = DataSource::instance();
    connect(ds, &DataSource::chatUpdate, this, &VoiceView::onChatUpdate);

    connect(ui->btnTalk, &QPushButton::pressed,  this, &VoiceView::onTalkPressed);
    connect(ui->btnTalk, &QPushButton::released, this, &VoiceView::onTalkReleased);
    connect(ui->btnClear, &QPushButton::clicked, this, [this] {
        ui->chatText->clear();
        m_chatStarted = false;
        ui->chatText->setText(QStringLiteral("会话已清空。按住下方按钮继续对话。"));
    });

    // 触摸屏上让对话区能按住拖动滚动（板端 480x272 没鼠标滚轮）
    QScroller::grabGesture(ui->chatText->viewport(), QScroller::LeftMouseButtonGesture);

    // 语音设置：点"语音设置"展开一行（勾选播报 + 音量滑块），"完成"即保存。
    // ★ 不用独立 QDialog：板端 linuxfb 下创建顶层窗口会段错误，
    //   只能在页面内互换显示（hintLabel ↔ setRow）。
    ui->ttsCheck->setChecked(SettingUtil::getBool(QStringLiteral("voice.tts.enable"), true));
    ui->volSlider->setValue(SettingUtil::getInt(QStringLiteral("voice.tts.volume"), 100));
    ui->volValue->setText(QStringLiteral("%1%").arg(ui->volSlider->value()));
    connect(ui->volSlider, &QSlider::valueChanged, this, [this](int v) {
        ui->volValue->setText(QStringLiteral("%1%").arg(v));
    });
    connect(ui->voiceSetBtn, &QPushButton::clicked, this, [this] {
        ui->hintLabel->hide();
        ui->setRow->show();
    });
    connect(ui->setOk, &QPushButton::clicked, this, [this] {
        SettingUtil::set(QStringLiteral("voice.tts.enable"),
                         ui->ttsCheck->isChecked() ? QStringLiteral("1") : QStringLiteral("0"));
        SettingUtil::set(QStringLiteral("voice.tts.volume"),
                         QString::number(ui->volSlider->value()));
        LogUtil::info("语音", QStringLiteral("播报=%1 音量=%2%")
                      .arg(ui->ttsCheck->isChecked() ? "开" : "关")
                      .arg(ui->volSlider->value()));
        ui->setRow->hide();
        ui->hintLabel->show();
    });

    // ★ 超时保护：AI 链路（录音上传→识别→大模型→合成）任何一环没回来，
    //   界面都不能永远卡在"请稍候"（实测：speechd 没起来时就是永久卡死）。
    m_thinkTimer = new QTimer(this);
    m_thinkTimer->setSingleShot(true);
    connect(m_thinkTimer, &QTimer::timeout, this, &VoiceView::onThinkTimeout);

    setState(Idle);
}

VoiceView::~VoiceView()
{
    delete ui;
}

void VoiceView::onTalkPressed()
{
    if (!DataSource::instance()->isReady()) {
        LogUtil::warn("语音", QStringLiteral("数据源未就绪，无法录音"));
        ui->statusLabel->setText(QStringLiteral("● 未连接板端，无法语音"));
        return;
    }
    // 每次重新说都恢复提示语（上次超时可能留了橙色告警）
    ui->hintLabel->setText(QStringLiteral("按住下方按钮说话：音频在板端采集，识别与大模型推理在 PC 端完成，回复经语音播报。"));
    ui->hintLabel->setStyleSheet(QStringLiteral("color:#6b7690; font-size:13px;"));
    DataSource::instance()->startRecord();
    setState(Listening);
}

void VoiceView::onTalkReleased()
{
    DataSource::instance()->stopRecord();
    setState(Thinking);
}

void VoiceView::onChatUpdate(const QString& type, const QString& text)
{
    if (type == QLatin1String("state")) {
        // 语音引擎起不来/出错时，由 SpeechEngine 透出 "error:xxx"
        if (text.startsWith(QLatin1String("error"))) {
            ui->hintLabel->setText(QStringLiteral("⚠ %1").arg(text.mid(text.indexOf(QLatin1Char(':')) + 1).trimmed()));
            ui->hintLabel->setStyleSheet(QStringLiteral("color:#e06b6b; font-size:13px;"));
            setState(Idle);
            return;
        }
        if (text == QLatin1String("thinking"))
            setState(Thinking);
        else if (text == QLatin1String("speaking"))
            setState(Speaking);
        else if (text == QLatin1String("listening"))
            setState(Listening);
        else
            setState(Idle);
        return;
    }
    if (type == QLatin1String("asr")) {
        appendChat(QStringLiteral("我：%1").arg(text));
        return;
    }
    if (type == QLatin1String("reply")) {
        appendChat(QStringLiteral("小余：%1").arg(text));
        return;
    }
}

void VoiceView::onThinkTimeout()
{
    if (m_state == Speaking) {
        // 收到 speaking 却迟迟等不到 idle（TTS 丢包/播放失败时会发生）
        // → 兜底回待机，别让状态栏永远停在"播报中"
        setState(Idle);
        LogUtil::warn("语音", QStringLiteral("播报状态超时未回待机，已复位"));
        return;
    }
    if (m_state != Thinking)
        return;
    setState(Idle);
    // 文案中性：可能只是没听到声音，也可能是语音服务没起来。
    // 不武断报"服务没响应"（实测说话时能正常用，误报会误导排查）。
    ui->hintLabel->setText(QStringLiteral("没有收到回复——可能没听到声音，请靠近麦克风再说一次；若每次都这样，检查 PC 端 speechd。"));
    ui->hintLabel->setStyleSheet(QStringLiteral("color:#e0a95b; font-size:13px;"));
    LogUtil::warn("语音", QStringLiteral("等待 AI 回复超时，已回到待机"));
}

void VoiceView::setState(State s)
{
    m_state = s;
    m_thinkTimer->stop();                 // 任何状态切换都先撤掉旧超时
    switch (s) {
    case Idle:
        ui->statusLabel->setText(QStringLiteral("● 待机 —— 按住下方按钮说话"));
        ui->btnTalk->setText(QStringLiteral("按住说话"));
        break;
    case Listening:
        ui->statusLabel->setText(QStringLiteral("● 正在听…… 松开结束"));
        ui->btnTalk->setText(QStringLiteral("松开结束"));
        break;
    case Thinking:
        ui->statusLabel->setText(QStringLiteral("● 思考中……"));
        ui->btnTalk->setText(QStringLiteral("请稍候"));
        ui->btnTalk->setEnabled(false);
        m_thinkTimer->start(12000);       // 12s 没回复就回待机，不卡界面
        return;
    case Speaking:
        ui->statusLabel->setText(QStringLiteral("● 播报中……"));
        ui->btnTalk->setText(QStringLiteral("按住说话"));
        ui->btnTalk->setEnabled(true);
        m_thinkTimer->start(30000);       // 30s 等不到 idle 就回待机（防卡死）
        return;
    }
    ui->btnTalk->setEnabled(true);
}

void VoiceView::appendChat(const QString& line)
{
    if (!m_chatStarted) {
        ui->chatText->clear();            // 首次对话清掉引导语，进入对话流
        m_chatStarted = true;
    }
    ui->chatText->append(line);
    // 自动滚到底部，保证新消息可见（长对话不再被截在下面看不到）
    QTextCursor c = ui->chatText->textCursor();
    c.movePosition(QTextCursor::End);
    ui->chatText->setTextCursor(c);
}
