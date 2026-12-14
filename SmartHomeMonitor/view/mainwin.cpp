#include "mainwin.h"
#include "ui_mainwin.h"

#include "view/dashboardview.h"
#include "view/monitorview.h"
#include "view/playbackview.h"
#include "view/alarmview.h"
#include "view/envview.h"
#include "view/voiceview.h"
#include "view/settingview.h"

#include "core/appcontext.h"
#include "core/global.h"
#include "core/logutil.h"
#include "core/iconprovider.h"
#include "view/screenfit.h"

#include <QButtonGroup>

MainWin::MainWin(QWidget* parent)
    : QWidget(parent), ui(new Ui::MainWin)
{
    ui->setupUi(this);

    // 导航按钮顺序与 Global::menuItems() 一致
    m_navBtns = { ui->btnDashboard, ui->btnMonitor, ui->btnPlayback,
                  ui->btnAlarm, ui->btnEnv, ui->btnVoice, ui->btnSetting };

    // 导航图标（语义一致：主控/监控/回放/报警/环境/语音/设置）
    static const QStringList navIcons = {
        "dashboard", "monitor", "playback", "alarm", "env", "voice", "setting"
    };
    const QList<MenuItem> menus = Global::menuItems();
    // 小屏导航用 2 字短名（导航栏窄，放不下"实时监控"4 字）
    const bool small = ScreenFit::isSmallScreen();
    m_navGroup = new QButtonGroup(this);
    m_navGroup->setExclusive(true);
    for (int i = 0; i < m_navBtns.size(); ++i) {
        m_navGroup->addButton(m_navBtns[i], i);
        if (!small) {
            m_navBtns[i]->setIcon(IconProvider::icon(navIcons[i]));
            m_navBtns[i]->setIconSize(QSize(20, 20));
        } else {
            // 小屏：完整文字 + 小图标（90px 宽里 14px 图标 + 4 字 12px 放得下）
            m_navBtns[i]->setStyleSheet(QStringLiteral("padding:2px 3px;text-align:left;"));
            m_navBtns[i]->setMinimumHeight(22);
            m_navBtns[i]->setIcon(IconProvider::icon(navIcons[i]));
            m_navBtns[i]->setIconSize(QSize(13, 13));
        }
        // 菜单文字保持与电脑端一致（实时监控 / 录像回放 / 报警查询 / 环境监测 / 语音管家 / 系统设置）
        if (i < menus.size())
            m_navBtns[i]->setText(menus[i].title);
        connect(m_navBtns[i], &QPushButton::clicked, this, [this, i]{ onNavClicked(i); });
    }
    // 副标题 "Smart Home Monitor" 在 90px 宽里放不下，小屏缩到 8px
    if (small) {
        ui->appSubtitle->setStyleSheet(QStringLiteral("color:#6b7690;font-size:8px;"));
    }
    ui->logoutBtn->setIcon(IconProvider::icon("logout", QColor("#e05252")));
    ui->logoutBtn->setIconSize(QSize(18, 18));

    // 7 个页面加入容器（顺序与菜单一致）
    ui->stackedWidget->addWidget(new DashboardView(this));   // 0
    ui->stackedWidget->addWidget(new MonitorView(this));     // 1
    ui->stackedWidget->addWidget(new PlaybackView(this));    // 2
    ui->stackedWidget->addWidget(new AlarmView(this));       // 3
    ui->stackedWidget->addWidget(new EnvView(this));         // 4
    ui->stackedWidget->addWidget(new VoiceView(this));       // 5
    ui->stackedWidget->addWidget(new SettingView(this));     // 6

    connect(ui->logoutBtn, &QPushButton::clicked, this, &MainWin::logoutRequested);

    // 默认进主控页
    m_navBtns.first()->setChecked(true);
    onNavClicked(0);

    // 小屏自适应：铺满屏幕 + 等比缩放（桌面大屏不生效）
    ScreenFit::fitWindow(this);
}

MainWin::~MainWin()
{
    delete ui;
}

void MainWin::applySession()
{
    AppContext* ctx = AppContext::instance();
    ui->userLabel->setText(QStringLiteral("%1（%2）")
                           .arg(ctx->userName())
                           .arg(ctx->isAdmin() ? "管理员" : "操作员"));

    // 权限：operator 无设备控制/配置权限，但页面仍可浏览（按钮级权限在各页内判）
    // 这里按导航 code 隐藏无权限页面
    const QList<MenuItem> menus = Global::menuItems();
    for (int i = 0; i < menus.size() && i < m_navBtns.size(); ++i) {
        m_navBtns[i]->setVisible(ctx->hasPriv(menus[i].privCode));
    }
}

void MainWin::onNavClicked(int index)
{
    if (index < 0 || index >= ui->stackedWidget->count())
        return;

    ui->stackedWidget->setCurrentIndex(index);
    ui->pageTitle->setText(m_navBtns[index]->text().trimmed());

    // 小屏上懒加载的页面第一次切进来时补做一次缩放
    ScreenFit::fitPage(ui->stackedWidget->widget(index));

    // 进入页面时刷新数据（主控/回放/报警需要）
    QWidget* w = ui->stackedWidget->widget(index);
    if (auto* d = qobject_cast<DashboardView*>(w)) d->refresh();
    else if (auto* p = qobject_cast<PlaybackView*>(w)) p->refreshList();
    else if (auto* a = qobject_cast<AlarmView*>(w)) a->refresh();
    else if (auto* s = qobject_cast<SettingView*>(w)) s->loadChannels();
    else if (auto* m = qobject_cast<MonitorView*>(w)) m->refreshChannelStates();
}
