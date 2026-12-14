#include "dashboardview.h"
#include "ui_dashboardview.h"
#include "controller/alarmcontroller.h"
#include "controller/monitorcontroller.h"
#include "core/datasource.h"
#include "core/settingutil.h"
#include "core/iconprovider.h"
#include "view/screenfit.h"

#include <QBuffer>
#include <QScrollArea>
#include <QApplication>
#include <QScreen>
#include <QLabel>

namespace {
// 生成"图标 + 文字"的富文本（PNG base64 内嵌，避免富文本 SVG 兼容问题）
QString iconText(const QString& icon, const QString& text, int size = 16)
{
    const QPixmap pm = IconProvider::pixmap(icon, size);
    QByteArray ba;
    QBuffer buf(&ba);
    buf.open(QIODevice::WriteOnly);
    pm.save(&buf, "PNG");
    return QStringLiteral("<img src='data:image/png;base64,%1' width='%2' height='%2'>&nbsp;%3")
        .arg(QString::fromLatin1(ba.toBase64())).arg(size).arg(text);
}
}

DashboardView::DashboardView(QWidget* parent)
    : QWidget(parent), ui(new Ui::DashboardView)
{
    ui->setupUi(this);

    // 数据卡片标题加语义图标（温度/湿度/烟雾/火焰/人体/距离）
    ui->lblTempTitle->setTextFormat(Qt::RichText);
    ui->lblTempTitle->setText(iconText("thermostat", "室内温度"));
    ui->lblHumTitle->setTextFormat(Qt::RichText);
    ui->lblHumTitle->setText(iconText("humidity", "室内湿度"));
    ui->lblSmokeTitle->setTextFormat(Qt::RichText);
    ui->lblSmokeTitle->setText(iconText("smoke", "烟雾浓度"));
    ui->lblFireTitle->setTextFormat(Qt::RichText);
    ui->lblFireTitle->setText(iconText("fire", "火焰检测"));
    ui->lblPirTitle->setTextFormat(Qt::RichText);
    ui->lblPirTitle->setText(iconText("person", "人体检测"));
    ui->lblDistTitle->setTextFormat(Qt::RichText);
    ui->lblDistTitle->setText(iconText("distance", "门口距离"));

    // 报警摘要表：3 列，隐藏表头
    ui->alarmTable->horizontalHeader()->setVisible(false);
    ui->alarmTable->verticalHeader()->setVisible(false);
    ui->alarmTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    // 小屏：卡片 2 行 + 底部两块在 177px 内容区放不下会被压扁，套 QScrollArea 让内容保持自然高度
    if (ScreenFit::isSmallScreen() && layout()) {
        QWidget* content = new QWidget;
        content->setObjectName(QStringLiteral("dashContent"));
        content->setLayout(layout());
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

    // 小屏：最近报警 3 列按内容给足宽度，超出部分左右拖动看完整文字
    if (ScreenFit::isSmallScreen()) {
        ScreenFit::enableTableHScroll(ui->alarmTable, {60, 180, 150});
    }

    // 报警新增/通道状态变化时自动刷新（原来只在构造时刷一次，模拟触发后主控页不更新）
    connect(AlarmController::instance(), &AlarmController::newAlarm,
            this, [this](const AlarmRow&) { this->refresh(); });
    connect(MonitorController::instance(), &MonitorController::channelStateChanged,
            this, [this](int, bool) { this->refresh(); });

    // 数据源 → 环境卡片实时刷新。走 DataSource 而不是 SensorHub：
    // PC 端没有传感器，数据是板端同步过来的，直连 SensorHub 在 PC 上永远是空值。
    connect(DataSource::instance(), &DataSource::sampleReady,
            this, &DashboardView::onSample, Qt::QueuedConnection);

    // 板端同步来新报警 / 配置合并完成时也刷一次（远程模式下列表要跟着更新）
    connect(DataSource::instance(), &DataSource::modeChanged,
            this, [this]() { this->refresh(); });

    refresh();
}

DashboardView::~DashboardView()
{
    delete ui;
}

void DashboardView::refresh()
{
    // 通道状态
    QStringList lines;
    for (int ch = 1; ch <= 4; ++ch) {
        const bool on = MonitorController::instance()->isEnabled(ch);
        lines << QStringLiteral("通道 %1：%2").arg(ch).arg(on ? "● 采集中" : "○ 未开启");
    }
    ui->channelStatusLabel->setText(lines.join("\n"));

    // 最近报警
    const QList<AlarmRow> alarms = AlarmController::instance()->alarms(QString(), -1, 8);
    ui->alarmTable->setRowCount(alarms.size());
    for (int i = 0; i < alarms.size(); ++i) {
        const AlarmRow& a = alarms[i];
        ui->alarmTable->setItem(i, 0, new QTableWidgetItem(a.typeText()));
        ui->alarmTable->setItem(i, 1, new QTableWidgetItem(a.detail));
        ui->alarmTable->setItem(i, 2, new QTableWidgetItem(a.createTime));
    }

    // 环境卡片也先按最近一次样本铺一遍（切页回来立即有值）
    renderEnv(DataSource::instance()->lastSample());
}

void DashboardView::onSample(const SensorSample& s)
{
    renderEnv(s);
}

void DashboardView::renderEnv(const SensorSample& s)
{
    const QString kGreen("color:#4caf50;");
    const QString kRed("color:#e05252;");
    const QString kGray("color:#8a95ad;");
    const QString kAmber("color:#d9a54f;");

    // 温湿度
    if (s.validDht) {
        ui->lblTempValue->setText(QString::number(s.tempC));
        ui->lblHumValue->setText(QString::number(s.humidity));
    } else {
        ui->lblTempValue->setText(QStringLiteral("--"));
        ui->lblHumValue->setText(QStringLiteral("--"));
    }

    // 烟雾（>阈值告警）
    if (s.validAds) {
        const double th = SettingUtil::getDouble(QStringLiteral("alarm.smoke.v"), 1.80);
        const bool alarm = s.smokeV > th;
        ui->lblSmokeValue->setText(alarm ? QStringLiteral("烟雾告警") : QStringLiteral("正常"));
        ui->lblSmokeValue->setStyleSheet(alarm ? kRed : kGreen);
    } else {
        ui->lblSmokeValue->setText(QStringLiteral("--"));
        ui->lblSmokeValue->setStyleSheet(kGray);
    }

    // 火焰（<阈值告警）
    if (s.validAds) {
        const double th = SettingUtil::getDouble(QStringLiteral("alarm.flame.v"), 1.50);
        const bool alarm = s.flameV < th;
        ui->lblFireValue->setText(alarm ? QStringLiteral("检测到火焰") : QStringLiteral("正常"));
        ui->lblFireValue->setStyleSheet(alarm ? kRed : kGreen);
    } else {
        ui->lblFireValue->setText(QStringLiteral("--"));
        ui->lblFireValue->setStyleSheet(kGray);
    }

    // 人体
    if (s.pir == 1) {
        ui->lblPirValue->setText(QStringLiteral("有人"));
        ui->lblPirValue->setStyleSheet(kAmber);
    } else if (s.pir == 0) {
        ui->lblPirValue->setText(QStringLiteral("无人"));
        ui->lblPirValue->setStyleSheet(kGreen);
    } else {
        ui->lblPirValue->setText(QStringLiteral("--"));
        ui->lblPirValue->setStyleSheet(kGray);
    }

    // 距离
    if (s.validDist) {
        ui->lblDistValue->setText(QStringLiteral("%1").arg(s.distanceCm, 0, 'f', 1));
    } else {
        ui->lblDistValue->setText(QStringLiteral("--"));
    }
}
