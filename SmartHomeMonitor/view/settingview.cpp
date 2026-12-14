#include "settingview.h"
#include "ui_settingview.h"
#include "controller/monitorcontroller.h"
#include "model/monitorchannelmodel.h"
#include "core/logutil.h"
#include "core/settingutil.h"
#include "core/netconfig.h"
#include "core/sensorhub.h"
#include "core/iconprovider.h"
#include "core/datasource.h"
#include "core/syncprotocol.h"
#include "net/remoteclient.h"
#include "view/screenfit.h"
#include "view/softkeyboard.h"

#include <QScrollArea>
#include <QGroupBox>
#include <QGridLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QShowEvent>
#include <QCoreApplication>

namespace {
struct FieldGroup {
    QComboBox* type;
    QLineEdit* cam;
    QLineEdit* dir;
    QSpinBox*  interval;
};
}

SettingView::SettingView(QWidget* parent)
    : QWidget(parent), ui(new Ui::SettingView)
{
    ui->setupUi(this);
    ui->btnSave->setIcon(IconProvider::icon("save", QColor("#ffffff")));
    ui->btnSave->setIconSize(QSize(16, 16));
    connect(ui->btnSave, &QPushButton::clicked, this, &SettingView::onSave);

    // 红外键7 / 小程序改布防时，这里的开关要跟着动。
    // 不监听的话表现为"有时同步有时不同步"——只有切页面重新 load 才刷新。
    connect(DataSource::instance(), &DataSource::settingChanged, this,
            [this](const QString& key, const QString& value) {
        if (key == QLatin1String("arm.enable")) {
            ui->armSwitch->setChecked(value == QLatin1String("1"));
        } else if (key == QLatin1String("threshold")) {
            // "烟雾,火焰,雨滴" 三值一起刷（小程序改阈值 / 另一端保存都要跟上）
            const QStringList p = value.split(QLatin1Char(','));
            if (p.size() == 3) {
                ui->smokeV->setValue(p.at(0).toDouble());
                ui->flameV->setValue(p.at(1).toDouble());
                ui->rainV->setValue(p.at(2).toDouble());
            }
        }
    });

    // 小屏点输入框弹软键盘（设备路径/录像目录都是英文，英文键盘够用）
    if (ScreenFit::isSmallScreen()) {
        QLineEdit* edits[] = { ui->ch1Cam, ui->ch1Dir, ui->ch2Cam, ui->ch2Dir,
                               ui->ch3Cam, ui->ch3Dir, ui->ch4Cam, ui->ch4Dir };
        for (QLineEdit* e : edits) {
            SoftKeyboard::attach(e);
            e->setMinimumWidth(135);   // 保证 /dev/video0 这类路径完整显示
        }
    }

    // 小屏：4 通道 × 2 行字段总高度超过屏高，套 QScrollArea 支持上下滑动
    if (ScreenFit::isSmallScreen() && layout()) {
        QWidget* content = new QWidget;
        content->setObjectName(QStringLiteral("settingContent"));
        content->setLayout(layout());               // 把原布局移到 content
        QScrollArea* sa = new QScrollArea(this);
        sa->setWidgetResizable(true);
        sa->setWidget(content);
        sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        sa->setStyleSheet(QStringLiteral(
            "QScrollArea{border:none;background:transparent;}"
            "QScrollBar:vertical{width:6px;background:#1d2333;}"
            "QScrollBar::handle:vertical{background:#3a4560;border-radius:3px;min-height:20px;}"));
        QVBoxLayout* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->addWidget(sa);
        ScreenFit::enableTouchScroll(sa);
    }

    loadChannels();
    buildSyncGroup();
}

SettingView::~SettingView()
{
    delete ui;
}

void SettingView::loadChannels()
{
    const QList<FieldGroup> groups = {
        { ui->ch1Type, ui->ch1Cam, ui->ch1Dir, ui->ch1Interval },
        { ui->ch2Type, ui->ch2Cam, ui->ch2Dir, ui->ch2Interval },
        { ui->ch3Type, ui->ch3Cam, ui->ch3Dir, ui->ch3Interval },
        { ui->ch4Type, ui->ch4Cam, ui->ch4Dir, ui->ch4Interval },
    };

    MonitorController* mc = MonitorController::instance();
    for (int i = 0; i < groups.size(); ++i) {
        const MonitorChannelInfo info = mc->channel(i + 1);
        groups[i].type->setCurrentIndex(info.sourceType == "rtsp" ? 1 : 0);
        groups[i].cam->setText(info.cameraName);
        groups[i].dir->setText(info.videoDir);
        groups[i].interval->setValue(info.intervalMin);
    }

    // 报警阈值 + 布防（二期：从 t_setting 读，改动即时生效）
    ui->smokeV->setValue(SettingUtil::getDouble("alarm.smoke.v", 1.80));
    ui->flameV->setValue(SettingUtil::getDouble("alarm.flame.v", 1.50));
    ui->rainV->setValue(SettingUtil::getDouble("alarm.rain.v", 1.50));
    ui->armSwitch->setChecked(SettingUtil::getBool("arm.enable", false));
}

void SettingView::onSave()
{
    const QList<FieldGroup> groups = {
        { ui->ch1Type, ui->ch1Cam, ui->ch1Dir, ui->ch1Interval },
        { ui->ch2Type, ui->ch2Cam, ui->ch2Dir, ui->ch2Interval },
        { ui->ch3Type, ui->ch3Cam, ui->ch3Dir, ui->ch3Interval },
        { ui->ch4Type, ui->ch4Cam, ui->ch4Dir, ui->ch4Interval },
    };

    MonitorController* mc = MonitorController::instance();
    int saved = 0;
    for (int i = 0; i < groups.size(); ++i) {
        const int ch = i + 1;
        const QString type = groups[i].type->currentIndex() == 1 ? "rtsp" : "local";
        const QString cam  = groups[i].cam->text().trimmed();
        const QString dir  = groups[i].dir->text().trimmed();

        // 入参校验：设备名/目录都空表示"这一路没配"，跳过
        if (cam.isEmpty() && dir.isEmpty())
            continue;

        if (cam.isEmpty()) {
            ui->saveStatusLabel->setText(QStringLiteral("通道%1 设备名不能为空").arg(ch));
            return;
        }

        if (mc->saveChannel(ch, type, cam, dir, dir + "/pic", groups[i].interval->value()))
            ++saved;
    }

    // 报警阈值 + 布防（t_setting，AlarmController / EnvView 运行时读取）
    // ★ 阈值/布防统一走 DataSource：写配置 + 镜像采集线程 + 广播 settingChanged
    //   + 远程模式自动推给板端。之前散着写三处，改一处漏一处，界面就不同步。
    DataSource* ds = DataSource::instance();
    ds->setArm(ui->armSwitch->isChecked());
    ds->setThresholds(ui->smokeV->value(), ui->flameV->value(), ui->rainV->value());

    // 同步地址改了也要能立即生效（不用重启程序）
    // ★ 走 NetConfig::save：同时写 t_setting（界面读）和 config/network.ini（手改也能对得上）
    if (m_syncHost && m_syncPort) {
        QString h = m_syncHost->text().trimmed();
        if (h.isEmpty())
            h = QStringLiteral("auto");     // 留空 = 启动时广播发现
        NetConfig::save(h, quint16(m_syncPort->value()));
    }

    ui->saveStatusLabel->setText(QStringLiteral("已保存 %1 路通道 + 报警阈值").arg(saved));
    refreshSyncStatus();
    LogUtil::info("设置", QStringLiteral("保存通道 %1 路、阈值 smoke=%2 flame=%3 rain=%4、布防=%5")
                  .arg(saved).arg(ui->smokeV->value()).arg(ui->flameV->value())
                  .arg(ui->rainV->value()).arg(ui->armSwitch->isChecked() ? "开" : "关"));
}

// ============================================================
//  数据同步分组（板端 ↔ PC 端）
//
//  为什么用代码建而不是画在 .ui 里：
//    板端和 PC 端编译的是同一份 settingview.ui。这个分组只在 PC 端有意义
//    （板端就是数据源，不需要"连谁"），但界面上留着也不碍事——
//    板端会显示"本机采集，无需配置"。用代码建能让这段逻辑集中在一处，
//    也不会让 .ui 每次改都重新生成 ui_settingview.h 引起大面积 diff。
// ============================================================
void SettingView::buildSyncGroup()
{
    if (!ui->rootLayout || !ui->alarmGroup)
        return;

    QGroupBox* box = new QGroupBox(this);
    box->setObjectName(QStringLiteral("syncGroup"));
    box->setTitle(QStringLiteral("数据同步（PC 端读取板端数据）"));

    QGridLayout* g = new QGridLayout(box);
    g->setObjectName(QStringLiteral("syncLayout"));
    g->setColumnStretch(1, 1);

    // ---- 第 0 行：当前数据来源（只读）----
    QLabel* srcTitle = new QLabel(QStringLiteral("数据来源"), box);
    QLabel* srcValue = new QLabel(box);
    srcValue->setObjectName(QStringLiteral("syncSourceLabel"));
    srcValue->setStyleSheet(QStringLiteral("color:#4caf50; font-weight:bold;"));
    g->addWidget(srcTitle, 0, 0);
    g->addWidget(srcValue, 0, 1, 1, 3);

    // ---- 第 1 行：板端地址 + 端口 ----
    QLabel* addrTitle = new QLabel(QStringLiteral("板端地址"), box);
    m_syncHost = new QLineEdit(box);
    m_syncHost->setObjectName(QStringLiteral("syncHost"));
    m_syncHost->setPlaceholderText(QStringLiteral("auto = 启动时广播发现，也可填 192.168.14.99"));
    {
        // host=auto 时不显示 "auto" 这四个字母，改成留空 + 提示语，
        // 否则用户以为要自己敲 "auto"，反而去改成一个错的 IP。
        const QString h = NetConfig::host();
        if (h.compare(QLatin1String("auto"), Qt::CaseInsensitive) != 0)
            m_syncHost->setText(h);
    }

    m_syncPort = new QSpinBox(box);
    m_syncPort->setObjectName(QStringLiteral("syncPort"));
    m_syncPort->setRange(1, 65535);
    m_syncPort->setValue(NetConfig::port());

    g->addWidget(addrTitle, 1, 0);
    g->addWidget(m_syncHost, 1, 1);
    g->addWidget(m_syncPort, 1, 2);

    // ---- 第 2 行：连接按钮 + 状态 ----
    m_syncBtn = new QPushButton(QStringLiteral("立即连接"), box);
    m_syncBtn->setObjectName(QStringLiteral("syncConnectBtn"));
    m_syncBtn->setCursor(Qt::PointingHandCursor);
    m_syncStatus = new QLabel(box);
    m_syncStatus->setObjectName(QStringLiteral("syncStatusLabel"));
    m_syncStatus->setWordWrap(true);
    g->addWidget(m_syncBtn, 2, 0);
    g->addWidget(m_syncStatus, 2, 1, 1, 3);

    // 小屏：地址框要软键盘，不然 480x272 上根本输不进 IP
    if (ScreenFit::isSmallScreen()) {
        SoftKeyboard::attach(m_syncHost);
        m_syncHost->setMinimumWidth(120);
    }

    // 插到"报警阈值"分组后面（保存按钮前面）
    const int idx = ui->rootLayout->indexOf(ui->alarmGroup);
    ui->rootLayout->insertWidget(idx >= 0 ? idx + 1 : ui->rootLayout->count(), box);

    connect(m_syncBtn, &QPushButton::clicked, this, &SettingView::onConnectRemote);

    // 数据源状态变化 → 刷新显示（比如板子重启后自动重连成功）
    connect(DataSource::instance(), &DataSource::remoteConnectedChanged,
            this, [this](bool) { refreshSyncStatus(); });

    // 首次显示：用 lambda 取一次来源文字，避免与 srcValue 的生命周期耦合
    srcValue->setText(DataSource::instance()->sourceText());

    refreshSyncStatus();
}

void SettingView::refreshSyncStatus()
{
    if (!m_syncStatus) return;

    DataSource* ds = DataSource::instance();

    // 来源标签（找同组的 objectName，不额外存成员）
    QLabel* srcValue = findChild<QLabel*>(QStringLiteral("syncSourceLabel"));
    if (srcValue) {
        srcValue->setText(ds->sourceText());
        srcValue->setStyleSheet(ds->isReady()
            ? QStringLiteral("color:#4caf50; font-weight:bold;")
            : QStringLiteral("color:#d9a54f; font-weight:bold;"));
    }

    if (!ds->isRemote()) {
        // 板端自己：不需要连谁，反而在对外提供服务
        m_syncHost->setEnabled(false);
        m_syncPort->setEnabled(false);
        m_syncBtn->setText(QStringLiteral("本机模式"));
        m_syncBtn->setEnabled(false);
        m_syncStatus->setText(QStringLiteral("本机 GPIO 就绪，同步服务监听 0.0.0.0:%1（供 PC 端连接）")
                              .arg(Sync::DefaultPort));
        m_syncStatus->setStyleSheet(QStringLiteral("color:#6b7690; font-size:11px;"));
        return;
    }

    m_syncHost->setEnabled(true);
    m_syncPort->setEnabled(true);
    m_syncBtn->setEnabled(true);

    // 数据源还没启动（离屏截图、或用户还没登录进主界面）：
    // 这时候"未配置/重连中"都是假象，如实说"未启动"更不容易误导
    if (!ds->isStarted()) {
        m_syncBtn->setText(QStringLiteral("立即连接"));
        m_syncStatus->setText(QStringLiteral("未启动（进入主界面后自动连接板端）"));
        m_syncStatus->setStyleSheet(QStringLiteral("color:#6b7690; font-size:11px;"));
        return;
    }

    RemoteClient* rc = RemoteClient::instance();
    const bool on = rc->isConnected();
    m_syncBtn->setText(on ? QStringLiteral("重新连接") : QStringLiteral("立即连接"));
    m_syncStatus->setText(rc->stateText());
    m_syncStatus->setStyleSheet(on
        ? QStringLiteral("color:#4caf50; font-size:11px;")
        : QStringLiteral("color:#d9a54f; font-size:11px;"));
}

void SettingView::onConnectRemote()
{
    if (!m_syncHost || !m_syncPort) return;

    DataSource* ds = DataSource::instance();
    if (!ds->isRemote()) {
        m_syncStatus->setText(QStringLiteral("本机模式（板端），无需连接"));
        return;
    }

    QString host = m_syncHost->text().trimmed();
    if (host.isEmpty()) {
        // 留空 = 自动：先广播找，找不到用兜底地址
        m_syncStatus->setText(QStringLiteral("广播查找板端…"));
        m_syncStatus->setStyleSheet(QStringLiteral("color:#d9a54f; font-size:11px;"));
        QCoreApplication::processEvents();      // 让上面这句先画出来再阻塞 0.9s
        const NetConfig::Endpoint ep = NetConfig::resolve(900);
        host = ep.host;
        m_syncPort->setValue(ep.port);
        NetConfig::save(QStringLiteral("auto"), ep.port);
    } else {
        NetConfig::save(host, quint16(m_syncPort->value()));
    }
    const quint16 port = quint16(m_syncPort->value());

    LogUtil::info("设置", QStringLiteral("手动连接板端 %1:%2").arg(host).arg(port));
    RemoteClient::instance()->stop();
    RemoteClient::instance()->start(host, port);

    // 状态由 connectedChanged 回调刷新；这里先给个"连接中"的即时反馈
    m_syncStatus->setText(QStringLiteral("正在连接 %1:%2 …").arg(host).arg(port));
    m_syncStatus->setStyleSheet(QStringLiteral("color:#d9a54f; font-size:11px;"));
}

void SettingView::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    // 切回本页时重刷一次：用户可能刚在环境页把板子断电，状态要是旧的就误导人
    refreshSyncStatus();
}
