#include "view/facepanel.h"
#include "core/facelogin.h"
#include "model/usermodel.h"
#include "view/screenfit.h"
#include "view/softkeyboard.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QTimer>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QEventLoop>
#include <QPainter>
#include <QPixmap>
#include <QShowEvent>
#include <QDebug>

namespace {

QRect largestFace(const QList<QRect> &faces)
{
    if (faces.isEmpty())
        return QRect();
    QRect best = faces.first();
    for (int i = 1; i < faces.size(); ++i)
        if (faces.at(i).width() * faces.at(i).height() > best.width() * best.height())
            best = faces.at(i);
    return best;
}

// 单核 528MHz：Haar 检测一帧 30~160ms，定时器固定 100ms 会让事件队列越堆越深，
// 表现为整页卡顿。改成"跑完再排下一次"，间隔按实际耗时自适应。
int nextInterval(int costMs)
{
    return qBound(40, costMs + 30, 400);
}

} // namespace

// ================================================================ 人脸登录面板

FaceLoginPanel::FaceLoginPanel(QWidget *parent)
    : QWidget(parent), m_hitCount(0), m_running(false), m_tick(0)
{
    QLabel *title = new QLabel(QStringLiteral("人脸识别登录"), this);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet(QStringLiteral("font-size:20px;font-weight:bold;color:#ffffff;"));

    m_videoLbl = new QLabel(this);
    m_videoLbl->setMinimumSize(300, 180);
    m_videoLbl->setStyleSheet(QStringLiteral("background-color:#0c0e14;border:1px solid #2a3146;border-radius:8px;"));
    m_videoLbl->setAlignment(Qt::AlignCenter);
    m_videoLbl->setText(QStringLiteral("摄像头画面"));

    m_statusLbl = new QLabel(QStringLiteral("正在打开摄像头 ..."), this);
    m_statusLbl->setAlignment(Qt::AlignCenter);
    m_statusLbl->setWordWrap(true);
    m_statusLbl->setStyleSheet(QStringLiteral("color:#8a95ad;font-size:13px;min-height:30px;"));

    m_retryBtn = new QPushButton(QStringLiteral("重新识别"), this);
    m_retryBtn->setObjectName(QStringLiteral("primaryBtn"));
    m_backBtn = new QPushButton(QStringLiteral("返 回"), this);
    m_backBtn->setObjectName(QStringLiteral("ghostBtn"));

    QHBoxLayout *btnRow = new QHBoxLayout();
    btnRow->addStretch();
    btnRow->addWidget(m_retryBtn);
    btnRow->addWidget(m_backBtn);
    btnRow->addStretch();

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(24, 16, 24, 16);
    root->setSpacing(10);
    root->addWidget(title);
    root->addWidget(m_videoLbl, 1);
    root->addWidget(m_statusLbl);
    root->addLayout(btnRow);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);     // 单次触发，处理完再排下一次（固定周期会堆积）
    connect(m_timer, &QTimer::timeout, this, &FaceLoginPanel::onFrameTick);
    connect(m_retryBtn, &QPushButton::clicked, this, &FaceLoginPanel::onRetryClicked);
    connect(m_backBtn, &QPushButton::clicked, this, [this]() {
        stopCapture();
        emit back();
    });

    ScreenFit::fitPage(this);
}

FaceLoginPanel::~FaceLoginPanel()
{
    stopCapture();
}

void FaceLoginPanel::stopCapture()
{
    m_running = false;
    if (m_timer)
        m_timer->stop();
    FaceLogin::instance()->closeCamera();
}

void FaceLoginPanel::rearm(int costMs)
{
    if (!m_running)
        return;
    m_timer->start(nextInterval(costMs));
}

void FaceLoginPanel::setStatus(const QString &text)
{
    if (text == m_statusText)
        return;                 // 文字没变就不碰 label：每帧重设文字会触发整页重排
    m_statusText = text;
    m_statusLbl->setText(text);
}

void FaceLoginPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);

    m_hitCount = 0;
    m_lastHitName.clear();
    m_tick = 0;
    m_lastFace = QRect();
    m_statusText.clear();

    FaceLogin *fl = FaceLogin::instance();
    if (!fl->isAvailable()) {
        m_statusLbl->setStyleSheet(QStringLiteral("color:#e05252;font-size:13px;"));
        setStatus(QStringLiteral("本机未启用 OpenCV，人脸登录不可用"));
        m_retryBtn->setEnabled(false);
        return;
    }

    if (fl->faceUserCount() == 0) {
        m_statusLbl->setStyleSheet(QStringLiteral("color:#d9a54f;font-size:13px;"));
        setStatus(QStringLiteral("暂无人脸数据，请先在登录页点【人脸采集】采集一次"));
        return;
    }

    // 开摄像头要 1~2s，先把"正在打开"刷到屏幕上，别让画面看起来死住
    m_statusLbl->setStyleSheet(QStringLiteral("color:#8a95ad;font-size:13px;min-height:30px;"));
    setStatus(QStringLiteral("正在打开摄像头 ..."));
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    if (!fl->openCamera()) {
        m_statusLbl->setStyleSheet(QStringLiteral("color:#e05252;font-size:13px;"));
        setStatus(QStringLiteral("摄像头打开失败，请检查是否被占用"));
        return;
    }

    setStatus(QStringLiteral("请正对摄像头 ..."));
    m_running = true;
    m_timer->start(40);
}

void FaceLoginPanel::onRetryClicked()
{
    m_hitCount = 0;
    m_lastHitName.clear();
    m_statusText.clear();
    setStatus(QStringLiteral("请正对摄像头 ..."));
    FaceLogin *fl = FaceLogin::instance();
    if (!fl->isCameraOpen() && !fl->openCamera()) {
        setStatus(QStringLiteral("摄像头打开失败，请检查是否被占用"));
        return;
    }
    if (!m_running) {
        m_running = true;
        m_timer->start(40);
    }
}

void FaceLoginPanel::onFrameTick()
{
    QElapsedTimer cost;
    cost.start();

    FaceLogin *fl = FaceLogin::instance();

    QImage frame;
    if (!fl->grabFrame(&frame) || frame.isNull()) {
        rearm((int)cost.elapsed());
        return;
    }

    ++m_tick;
    // 隔帧检测（中间帧复用上次人脸框）：实测 320x240 全尺寸 Haar 157ms、
    // 降到 160x120 后 34ms，再隔帧就是 ~5fps 检测 / 满帧预览，界面不再卡
    if (m_tick % 2 == 1 || m_lastFace.isNull()) {
        const QList<QRect> faces = fl->detectFaces(frame);
        if (faces.isEmpty()) {
            m_lastFace = QRect();
            m_hitCount = 0;
            m_lastHitName.clear();
            setStatus(QStringLiteral("未检测到人脸，请正对摄像头"));
            m_videoLbl->setPixmap(QPixmap::fromImage(frame).scaled(m_videoLbl->size(),
                                                                  Qt::KeepAspectRatio));
            rearm((int)cost.elapsed());
            return;
        }
        m_lastFace = largestFace(faces);
    }

    const QRect face = m_lastFace;
    const QImage sample = fl->cropFace(frame, face);

    QString account;
    double  distance = 0;
    if (fl->recognize(sample, &account, &distance) && !account.isEmpty()) {
        if (account == m_lastHitName)
            ++m_hitCount;
        else {
            m_lastHitName = account;
            m_hitCount = 1;
        }

        int percent = 100 - static_cast<int>(distance);
        if (percent < 0)
            percent = 0;
        setStatus(QStringLiteral("识别中：%1  相似度 %2%%  (%3/3)")
                  .arg(account).arg(percent).arg(m_hitCount));

        if (m_hitCount >= 3) {
            stopCapture();
            emit loginSuccess(account);
            return;
        }
    } else {
        m_hitCount = 0;
        m_lastHitName.clear();
        // 区分两类失败：还没人采集过 / 未识别到已注册用户
        if (fl->faceUserCount() <= 0)
            setStatus(QStringLiteral("暂无人脸数据，请先在登录页点【人脸采集】"));
        else
            setStatus(QStringLiteral("未识别到已注册用户，请正对摄像头或先采集人脸"));
    }

    QImage shown = frame;
    QPainter p(&shown);
    p.setPen(QPen(QColor(0, 255, 0), 3));
    p.drawRect(face);
    p.end();
    m_videoLbl->setPixmap(QPixmap::fromImage(shown).scaled(m_videoLbl->size(),
                                                          Qt::KeepAspectRatio));

    rearm((int)cost.elapsed());
}

// ================================================================ 人脸采集面板

FaceEnrollPanel::FaceEnrollPanel(QWidget *parent)
    : QWidget(parent), m_frameCount(0), m_sampleTotal(20),
      m_running(false), m_sampling(false), m_tick(0)
{
    QLabel *title = new QLabel(QStringLiteral("人脸采集"), this);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet(QStringLiteral("font-size:20px;font-weight:bold;color:#ffffff;"));

    QLabel *accountLabel = new QLabel(QStringLiteral("账 号"), this);
    accountLabel->setStyleSheet(QStringLiteral("color:#a8b1c7;"));
    m_accountEdit = new QLineEdit(this);
    m_accountEdit->setPlaceholderText(QStringLiteral("输入系统已有账号，如 admin"));
    m_accountEdit->setMaxLength(20);

    QHBoxLayout *accountRow = new QHBoxLayout();
    accountRow->addWidget(accountLabel);
    accountRow->addWidget(m_accountEdit, 1);

    m_videoLbl = new QLabel(this);
    m_videoLbl->setMinimumSize(300, 160);
    m_videoLbl->setStyleSheet(QStringLiteral("background-color:#0c0e14;border:1px solid #2a3146;border-radius:8px;"));
    m_videoLbl->setAlignment(Qt::AlignCenter);
    m_videoLbl->setText(QStringLiteral("摄像头画面"));

    m_statusLbl = new QLabel(QStringLiteral("输入账号，点【开始采集】"), this);
    m_statusLbl->setAlignment(Qt::AlignCenter);
    m_statusLbl->setWordWrap(true);
    m_statusLbl->setStyleSheet(QStringLiteral("color:#8a95ad;font-size:13px;min-height:30px;"));

    m_startBtn = new QPushButton(QStringLiteral("开始采集"), this);
    m_startBtn->setObjectName(QStringLiteral("primaryBtn"));
    m_backBtn = new QPushButton(QStringLiteral("返 回"), this);
    m_backBtn->setObjectName(QStringLiteral("ghostBtn"));

    QHBoxLayout *btnRow = new QHBoxLayout();
    btnRow->addStretch();
    btnRow->addWidget(m_startBtn);
    btnRow->addWidget(m_backBtn);
    btnRow->addStretch();

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(24, 16, 24, 16);
    root->setSpacing(10);
    root->addWidget(title);
    root->addLayout(accountRow);
    root->addWidget(m_videoLbl, 1);
    root->addWidget(m_statusLbl);
    root->addLayout(btnRow);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &FaceEnrollPanel::onFrameTick);
    connect(m_startBtn, &QPushButton::clicked, this, &FaceEnrollPanel::onStartClicked);
    connect(m_backBtn, &QPushButton::clicked, this, [this]() {
        stopCapture();
        emit back();
    });

    // 板子无物理键盘：账号框点击弹软键盘（复用 LoginWin 上已创建的那个键盘实例）
    SoftKeyboard::attach(m_accountEdit);

    ScreenFit::fitPage(this);
}

FaceEnrollPanel::~FaceEnrollPanel()
{
    stopCapture();
}

void FaceEnrollPanel::stopCapture()
{
    m_running = false;
    m_sampling = false;
    if (m_timer)
        m_timer->stop();
    FaceLogin::instance()->closeCamera();
}

void FaceEnrollPanel::rearm(int costMs)
{
    if (!m_running)
        return;
    m_timer->start(nextInterval(costMs));
}

void FaceEnrollPanel::setStatus(const QString &text)
{
    if (text == m_statusText)
        return;
    m_statusText = text;
    m_statusLbl->setText(text);
}

void FaceEnrollPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);

    m_tick = 0;
    m_lastFace = QRect();
    m_statusText.clear();
    m_samples.clear();
    m_frameCount = 0;
    m_sampling = false;
    m_startBtn->setEnabled(true);

    FaceLogin *fl = FaceLogin::instance();
    if (!fl->isAvailable()) {
        setStatus(QStringLiteral("本机未启用 OpenCV，人脸采集不可用"));
        return;
    }

    // 进页面就把摄像头开起来做预览（否则一片黑，看着像"卡住"）。
    // 开摄像头要 1~2s，先把提示刷上屏再阻塞打开。
    setStatus(QStringLiteral("正在打开摄像头 ..."));
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    if (!fl->openCamera()) {
        m_statusLbl->setStyleSheet(QStringLiteral("color:#e05252;font-size:13px;"));
        setStatus(QStringLiteral("摄像头打开失败，请检查是否被占用（先关掉实时监控通道）"));
        return;
    }

    m_statusLbl->setStyleSheet(QStringLiteral("color:#8a95ad;font-size:13px;min-height:30px;"));
    setStatus(QStringLiteral("输入账号，点【开始采集】"));
    m_running = true;
    m_timer->start(40);
}

void FaceEnrollPanel::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    stopCapture();
}

void FaceEnrollPanel::onStartClicked()
{
    const QString account = m_accountEdit->text().trimmed();
    if (account.isEmpty()) {
        setStatus(QStringLiteral("请先输入账号"));
        m_accountEdit->setFocus();
        return;
    }

    // 账号必须是系统已有用户（人脸登录最后要按账号落到 t_user）
    UserModel um;
    if (!um.findByAccount(account).valid) {
        setStatus(QStringLiteral("账号不存在，请用系统已有账号（admin / operator）"));
        return;
    }

    FaceLogin *fl = FaceLogin::instance();
    if (!fl->isAvailable()) {
        setStatus(QStringLiteral("本机未启用 OpenCV，人脸采集不可用"));
        return;
    }

    if (!fl->openCamera()) {
        setStatus(QStringLiteral("摄像头打开失败，请检查是否被占用"));
        return;
    }

    if (fl->faceAccountExist(account))
        setStatus(QStringLiteral("该账号已采集过，将覆盖重采 ..."));
    else
        setStatus(QStringLiteral("正在采集，请正对摄像头 ..."));

    m_samples.clear();
    m_frameCount = 0;
    m_lastFace = QRect();
    m_sampling = true;
    m_startBtn->setEnabled(false);

    if (!m_running) {
        m_running = true;
        m_timer->start(40);
    }
}

void FaceEnrollPanel::onFrameTick()
{
    QElapsedTimer cost;
    cost.start();

    FaceLogin *fl = FaceLogin::instance();

    QImage frame;
    if (!fl->grabFrame(&frame) || frame.isNull()) {
        rearm((int)cost.elapsed());
        return;
    }

    ++m_tick;
    // 隔帧检测：Haar 全尺寸 157ms/帧、半尺寸 34ms/帧（板端实测），
    // 固定 100ms 定时器必然堆队列 → 整页卡顿。这里降采样 + 隔帧 + 单次续排。
    if (m_tick % 2 == 1 || m_lastFace.isNull()) {
        const QList<QRect> faces = fl->detectFaces(frame);
        if (faces.isEmpty()) {
            m_lastFace = QRect();
            if (m_sampling)
                setStatus(QStringLiteral("未检测到人脸，请正对摄像头"));
            m_videoLbl->setPixmap(QPixmap::fromImage(frame).scaled(m_videoLbl->size(),
                                                                  Qt::KeepAspectRatio));
            rearm((int)cost.elapsed());
            return;
        }
        m_lastFace = largestFace(faces);
    }

    const QRect face = m_lastFace;

    // 每 3 帧采一张，保证样本之间有变化（只在点了"开始采集"之后才采）
    if (m_sampling) {
        ++m_frameCount;
        if (m_frameCount % 3 == 0 && m_samples.size() < m_sampleTotal) {
            const QImage sample = fl->cropFace(frame, face);
            if (!sample.isNull()) {
                m_samples.append(sample);
                setStatus(QStringLiteral("已采集 %1/%2，请正对摄像头 ...")
                          .arg(m_samples.size()).arg(m_sampleTotal));
            }
        }
    }

    if (m_sampling && m_samples.size() >= m_sampleTotal) {
        m_running = false;
        m_sampling = false;
        m_timer->stop();
        fl->closeCamera();

        const QString account = m_accountEdit->text().trimmed();
        // 存 20 张样本 + 全量重训 LBPH，单核上要 1~2s，先把提示刷上屏
        setStatus(QStringLiteral("正在生成人脸模板 ..."));
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

        if (fl->enroll(account, m_samples)) {
            setStatus(QStringLiteral("采集完成：%1，现在可返回用人脸登录").arg(account));
            m_samples.clear();
            m_startBtn->setEnabled(true);
            emit enrolled(account);
        } else {
            setStatus(QStringLiteral("采集保存失败，请重试"));
            m_samples.clear();
            m_frameCount = 0;
            m_startBtn->setEnabled(true);
        }
        return;
    }

    QImage shown = frame;
    QPainter p(&shown);
    p.setPen(QPen(QColor(0, 255, 0), 3));
    p.drawRect(face);
    p.end();
    m_videoLbl->setPixmap(QPixmap::fromImage(shown).scaled(m_videoLbl->size(),
                                                          Qt::KeepAspectRatio));

    rearm((int)cost.elapsed());
}
