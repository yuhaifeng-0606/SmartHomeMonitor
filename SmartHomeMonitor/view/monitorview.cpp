#include "monitorview.h"
#include "ui_monitorview.h"
#include "controller/monitorcontroller.h"
#include "core/logutil.h"
#include "core/iconprovider.h"
#include "view/screenfit.h"

#include <QComboBox>

namespace {

// 通道下拉框尺寸：小屏按像素给死（不能用 ScreenFit::sz，主窗口的 s≈0.34 会缩成一条），
// 桌面给宽松一点。高度 22px 在小屏上是能点中的触控尺寸。
QSize singleComboSize()
{
    return ScreenFit::isSmallScreen() ? QSize(74, 22) : QSize(130, 30);
}

} // namespace

MonitorView::MonitorView(QWidget* parent)
    : QWidget(parent), ui(new Ui::MonitorView),
      m_singleCombo(nullptr), m_singleMode(false), m_singleCh(1)
{
    ui->setupUi(this);

    // 小屏：通道按钮 QSS padding 太大导致"通道1 开启"被裁，改紧凑 padding + 短文字
    if (ScreenFit::isSmallScreen()) {
        QPushButton* chBtns[] = { ui->btnCh1, ui->btnCh2, ui->btnCh3, ui->btnCh4 };
        for (int i = 0; i < 4; ++i) {
            chBtns[i]->setStyleSheet(QStringLiteral("padding:2px 4px;"));
            chBtns[i]->setMinimumHeight(24);
        }
        ui->btnRecord->setStyleSheet(QStringLiteral("padding:2px 6px;"));
        ui->btnRecord->setMinimumHeight(24);
    }

    // 分屏切换按钮图标
    ui->btnLayout1->setIcon(IconProvider::icon("grid1"));
    ui->btnLayout1->setIconSize(QSize(18, 18));
    ui->btnLayout4->setIcon(IconProvider::icon("grid4"));
    ui->btnLayout4->setIconSize(QSize(18, 18));

    // 单画面模式的通道下拉：原来单画面固定显示通道1，开了别的通道就什么都看不到。
    // 现在单画面只留 1 号格，格子内容由这个下拉框决定。
    // 位置放在画面格左上角（浮在视频上）——顶部工具条已经排满，塞进去会把
    // "多路实时监控"标题和分屏按钮挤扁。
    m_singleCombo = new QComboBox(ui->videoCell1);
    for (int i = 1; i <= 4; ++i)
        m_singleCombo->addItem(QStringLiteral("通道%1").arg(i));
    m_singleCombo->setFocusPolicy(Qt::NoFocus);
    m_singleCombo->setVisible(false);
    m_singleCombo->setGeometry(QRect(QPoint(10, 10), singleComboSize()));
    connect(m_singleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int idx) {
        m_singleCh = idx + 1;
        refreshSingleCell();
    });

    m_labels[1] = ui->videoLabel1;
    m_labels[2] = ui->videoLabel2;
    m_labels[3] = ui->videoLabel3;
    m_labels[4] = ui->videoLabel4;

    // 帧画面：controller → 本页
    connect(MonitorController::instance(), &MonitorController::toImg,
            this, &MonitorView::onFrame);

    // 通道状态变化：单路互斥时 controller 会自动关闭其他通道，
    // 这里同步清空被关通道的画面（否则卡在最后一帧）
    connect(MonitorController::instance(), &MonitorController::channelStateChanged,
            this, [this](int ch, bool running) {
        m_activeChannels.remove(ch);
        if (!running) {
            if (m_singleMode) {
                // 单画面：只有当前显示的通道被关才需要刷新占位文字
                if (ch == m_singleCh)
                    refreshSingleCell();
            } else {
                QLabel* lb = m_labels.value(ch);
                if (lb) {
                    lb->setPixmap(QPixmap());
                    lb->setText(QStringLiteral("通道 %1 未开启").arg(ch));
                }
            }
        }
        refreshChannelStates();
    });

    // 通道开关按钮
    const QList<QPushButton*> btns = { ui->btnCh1, ui->btnCh2, ui->btnCh3, ui->btnCh4 };
    for (int i = 0; i < btns.size(); ++i) {
        const int ch = i + 1;
        connect(btns[i], &QPushButton::clicked, this, [this, ch, btns, i](bool checked) {
            MonitorController* mc = MonitorController::instance();
            if (checked) {
                if (!mc->setEnabled(ch, true)) {
                    btns[i]->setChecked(false);
                    ui->statusLabel->setText(QStringLiteral("通道%1 启动失败：%2").arg(ch).arg(mc->lastError()));
                    refreshChannelStates();
                    return;
                }
                m_activeChannels.insert(ch);
                // 右下角状态提示：启动成功也要更新（原来只在失败时写，导致成功后文字不变）
                ui->statusLabel->setText(QStringLiteral("通道%1 启动采集").arg(ch));
                m_labels[ch]->setText(QStringLiteral("通道 %1 连接中…").arg(ch));
                // 单画面：开了哪个通道就直接看哪个，不用再去下拉里手动选
                if (m_singleMode) {
                    if (m_singleCombo->currentIndex() != ch - 1)
                        m_singleCombo->setCurrentIndex(ch - 1);   // 触发 refreshSingleCell
                    else
                        refreshSingleCell();
                }
            } else {
                m_activeChannels.remove(ch);
                mc->setEnabled(ch, false);
                ui->statusLabel->setText(QStringLiteral("通道%1 已停止").arg(ch));
                // 关闭：清空画面（只 setText 不够，pixmap 会留着最后一帧）
                m_labels[ch]->setPixmap(QPixmap());
                m_labels[ch]->setText(QStringLiteral("通道 %1 未开启").arg(ch));
            }
            // 按钮文字反映状态（"已开"/"未开"），开启/关闭后必须刷新
            refreshChannelStates();
        });
    }

    // 手动录像：toggle 当前选中/最新操作的通道。简单起见录"最后点击开启的通道"
    connect(ui->btnRecord, &QPushButton::clicked, this, [this] {
        MonitorController* mc = MonitorController::instance();
        // 找到正在采集的通道
        int ch = 0;
        for (int i = 1; i <= 4; ++i) {
            if (mc->isEnabled(i)) { ch = i; break; }
        }
        if (ch == 0) {
            ui->statusLabel->setText(QStringLiteral("请先开启一个通道"));
            ui->btnRecord->setChecked(false);
            return;
        }
        if (!mc->toggleRecord(ch)) {
            ui->statusLabel->setText(QStringLiteral("录像失败"));
            ui->btnRecord->setChecked(false);
        }
    });
    // 录像状态 → 按钮 + 状态栏
    connect(MonitorController::instance(), &MonitorController::recordStateChanged, this,
            [this](int ch, bool rec) {
        ui->btnRecord->setChecked(rec);
        ui->btnRecord->setText(rec ? QStringLiteral("停止") : QStringLiteral("录像"));
        ui->statusLabel->setText(rec ? QStringLiteral("通道%1 录像中…").arg(ch)
                                     : QStringLiteral("通道%1 已停止录像").arg(ch));
    });

    // 分屏切换
    connect(ui->btnLayout1, &QPushButton::clicked, this, [this]{ applyLayoutMode(false); });
    connect(ui->btnLayout4, &QPushButton::clicked, this, [this]{ applyLayoutMode(true); });

    refreshChannelStates();
}

MonitorView::~MonitorView()
{
    delete ui;
}

void MonitorView::onFrame(int channel, const QImage& img)
{
    int slot = channel;
    if (m_singleMode) {
        // 单画面：只显示下拉框选中的那个通道，画面统一画到 1 号格
        if (channel != m_singleCh)
            return;
        slot = 1;
    }
    QLabel* lb = m_labels.value(slot);
    if (!lb) return;
    // 本页已关闭该通道：丢弃队列里延迟到达的旧帧（否则清空的画面又被最后一帧盖住）
    if (!m_activeChannels.contains(channel)) return;
    lb->setPixmap(QPixmap::fromImage(img));
    lb->setText(QString());
}

QLabel* MonitorView::labelFor(int channel)
{
    return m_labels.value(channel);
}

void MonitorView::applyLayoutMode(bool fourSplit)
{
    m_singleMode = !fourSplit;
    ui->btnLayout1->setChecked(m_singleMode);
    ui->btnLayout4->setChecked(fourSplit);

    // 四画面：四格常驻；单画面：只留 1 号格（内容 = 下拉框选的通道）
    ui->videoCell2->setVisible(fourSplit);
    ui->videoCell3->setVisible(fourSplit);
    ui->videoCell4->setVisible(fourSplit);
    if (m_singleCombo)
        m_singleCombo->setVisible(m_singleMode);
    if (m_singleMode && m_singleCombo) {
        m_singleCombo->setGeometry(QRect(QPoint(10, 10), singleComboSize()));
        m_singleCombo->raise();          // 浮在视频画面之上
    }

    if (m_singleMode) {
        refreshSingleCell();
    } else {
        // 回四画面：清掉各格残留帧，等新帧进来（没开的通道显示"未开启"）
        for (int ch = 1; ch <= 4; ++ch) {
            QLabel* lb = m_labels.value(ch);
            if (!lb)
                continue;
            lb->setPixmap(QPixmap());
            if (!m_activeChannels.contains(ch))
                lb->setText(QStringLiteral("通道 %1 未开启").arg(ch));
        }
    }
}

void MonitorView::refreshSingleCell()
{
    if (!m_singleMode)
        return;
    QLabel* lb = ui->videoLabel1;
    if (!lb)
        return;
    lb->setPixmap(QPixmap());
    if (MonitorController::instance()->isEnabled(m_singleCh))
        lb->setText(QStringLiteral("通道 %1 连接中…").arg(m_singleCh));
    else
        lb->setText(QStringLiteral("通道 %1 未开启").arg(m_singleCh));
}

void MonitorView::refreshChannelStates()
{
    MonitorController* mc = MonitorController::instance();
    const QList<QPushButton*> btns = { ui->btnCh1, ui->btnCh2, ui->btnCh3, ui->btnCh4 };
    for (int i = 0; i < btns.size(); ++i) {
        const int ch = i + 1;
        const bool on = mc->isEnabled(ch);
        // 同步本地开启集合（单路互斥时旧通道会被 controller 自动关掉）
        if (on) m_activeChannels.insert(ch); else m_activeChannels.remove(ch);
        btns[i]->setChecked(on);
        // 按钮显示"当前状态"而非"点击后的动作"，开启态蓝底白字一眼可辨
        btns[i]->setText(QStringLiteral("通道%1 %2").arg(ch).arg(on ? "已开" : "未开"));
        if (ScreenFit::isSmallScreen()) {
            btns[i]->setStyleSheet(on
                ? QStringLiteral("background:#2f6bff;color:#ffffff;border:none;"
                                 "border-radius:6px;padding:2px 4px;")
                : QStringLiteral("padding:2px 4px;"));
        }
    }
}
