#include "envview.h"
#include "ui_envview.h"
#include "view/screenfit.h"
#include "core/datasource.h"
#include "core/sensorbus.h"
#include "core/settingutil.h"
#include "core/logutil.h"

#include <QTableWidgetItem>
#include <QHeaderView>
#include <QShowEvent>
#include <QTimer>
#include <QPushButton>

namespace {

// ---- 颜色 ----
const QColor kGreen (0x4c, 0xaf, 0x50);   // 正常
const QColor kRed   (0xe0, 0x52, 0x52);   // 告警
const QColor kGray  (0x8a, 0x95, 0xad);   // 离线
const QColor kAmber (0xd9, 0xa5, 0x4f);   // 提示（有人 / 降雨）
const QColor kText  (0xd6, 0xdc, 0xe8);   // 普通文字

const char* kOffline = "--";

} // namespace

EnvView::EnvView(QWidget* parent)
    : QWidget(parent), ui(new Ui::EnvView)
{
    ui->setupUi(this);

    ui->sensorTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ui->sensorTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    // 小屏：行高压到 20px（默认行高按字体算会到 50+），列宽收紧，一屏能看 7 行以上
    if (ScreenFit::isSmallScreen()) {
        ui->sensorTable->verticalHeader()->setDefaultSectionSize(20);
        ui->sensorTable->verticalHeader()->setMinimumSectionSize(18);
        ui->sensorTable->verticalHeader()->setVisible(false);
        // 各列按内容给足宽度，超出左右拖动（状态列"检测到降雨"要放得下）
        ScreenFit::enableTableHScroll(ui->sensorTable, {34, 60, 68, 84, 78, 150});
    }

    buildTable();

    // 数据来源说明要跟着模式走：PC 端没有 SensorHub，还写"来自 SensorHub 采集线程"
    // 会让人以为本机在采（然后疑惑为什么全是空值）
    QLabel* hint = findChild<QLabel*>(QStringLiteral("hintLabel"));
    if (hint && DataSource::instance()->isRemote()) {
        hint->setText(QStringLiteral("远程数据来自 %1（板端 1s 推送一帧）：温度/湿度/四路模拟量/人体红外/超声波")
                      .arg(DataSource::instance()->sourceText()));
    }

    // 数据源 → 本页。走 DataSource 门面：板端是本机采集，PC 端是板端同步过来，
    // 本页不需要知道区别，也不用改一行渲染逻辑。
    connect(DataSource::instance(), &DataSource::sampleReady,
            this, &EnvView::onSample, Qt::QueuedConnection);

    // ---- 设备控制（二期）----
    connect(ui->buzzerBtn, &QPushButton::clicked, this, &EnvView::onBuzzer);
    connect(ui->ledBtn,    &QPushButton::toggled, this, &EnvView::onLed);
    connect(ui->fanBtn,    &QPushButton::toggled, this, &EnvView::onFan);
    connect(ui->servoBtn,  &QPushButton::clicked, this, &EnvView::onServo);
}

EnvView::~EnvView()
{
    delete ui;
}

void EnvView::buildTable()
{
    // 引脚以 docs/SENSOR-BRINGUP.md 的「新接线总表（板子实测修订）」为准，
    // 旧版引脚（GPIO_1~5 / CN4 pin9/13/17）在实物上已失效作废，不要改回去
    struct Row { QString name, model, pin; };
    const QList<Row> rows = {
        { "温湿度",   "DHT11",     "CN3p16"    },   // gpio119
        { "烟雾",     "MQ-2",      "ADS A0"    },
        { "火焰",     "HW-484",    "ADS A1"    },
        { "人体红外", "HC-SR501",  "CN3p36"    },   // gpio120
        { "雨滴",     "MH-RD",     "ADS A2"    },
        { "超声波",   "HC-SR04",   "p7/p37"    },   // gpio27/26
        { "光敏",     "光敏电阻",  "ADS A3"    },
        { "蜂鸣器",   "MH-FMD",    "CN4p16"    },   // gpio128 低触发（114 的 mux 非 ALT5）
        { "LED",      "LED模块",   "CN3p26"    },   // gpio18（原风扇脚）
        { "继电器",   "3路继电器", "p18/10"    },   // 130/25（T1=p35 已给风扇）
        { "风扇",     "继电器T1",  "CN3p35"    },   // gpio121（MOS 模块输入级失效）
    };

    ui->sensorTable->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        ui->sensorTable->setItem(i, 0, new QTableWidgetItem(QString::number(i + 1)));
        ui->sensorTable->setItem(i, 1, new QTableWidgetItem(rows[i].name));
        ui->sensorTable->setItem(i, 2, new QTableWidgetItem(rows[i].model));
        ui->sensorTable->setItem(i, 3, new QTableWidgetItem(QString::fromLatin1(kOffline)));
        ui->sensorTable->setItem(i, 4, new QTableWidgetItem(QStringLiteral("等待采集")));
        ui->sensorTable->setItem(i, 5, new QTableWidgetItem(rows[i].pin));
        // 值/状态两列靠右/居中
        ui->sensorTable->item(i, 3)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ui->sensorTable->item(i, 4)->setTextAlignment(Qt::AlignCenter);
    }
}

void EnvView::setCell(int row, int col, const QString& text,
                      const QColor& color, bool bold)
{
    QTableWidgetItem* it = ui->sensorTable->item(row, col);
    if (!it) {
        it = new QTableWidgetItem;
        ui->sensorTable->setItem(row, col, it);
    }
    it->setText(text);
    it->setForeground(QBrush(color));
    QFont f = it->font();
    f.setBold(bold);
    it->setFont(f);
}

void EnvView::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // 切页回来先铺一遍上一次的结果（避免等最多 200ms 才出现数字）
    render(DataSource::instance()->lastSample());
}

void EnvView::onSample(const SensorSample& s)
{
    render(s);
}

void EnvView::render(const SensorSample& s)
{
    // ---- 温湿度 ----
    if (s.validDht) {
        setCell(RowDht, 3, QStringLiteral("%1℃ / %2%").arg(s.tempC).arg(s.humidity), kText, true);
        setCell(RowDht, 4, QStringLiteral("正常"), kGreen);
    } else {
        setCell(RowDht, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowDht, 4, QStringLiteral("离线"), kGray);
    }

    // ---- 烟雾 ----
    if (s.validAds) {
        const double th = SettingUtil::getDouble(QStringLiteral("alarm.smoke.v"), 1.80);
        const bool alarm = s.smokeV > th;
        setCell(RowSmoke, 3, QStringLiteral("%1 V").arg(s.smokeV, 0, 'f', 3),
                alarm ? kRed : kText, alarm);
        setCell(RowSmoke, 4, alarm ? QStringLiteral("烟雾告警") : QStringLiteral("正常"),
                alarm ? kRed : kGreen, alarm);
    } else {
        setCell(RowSmoke, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowSmoke, 4, QStringLiteral("离线"), kGray);
    }

    // ---- 火焰（无火高电平，着火降低）----
    if (s.validAds) {
        const double th = SettingUtil::getDouble(QStringLiteral("alarm.flame.v"), 1.50);
        const bool alarm = s.flameV < th;
        setCell(RowFlame, 3, QStringLiteral("%1 V").arg(s.flameV, 0, 'f', 3),
                alarm ? kRed : kText, alarm);
        setCell(RowFlame, 4, alarm ? QStringLiteral("检测到火焰") : QStringLiteral("正常"),
                alarm ? kRed : kGreen, alarm);
    } else {
        setCell(RowFlame, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowFlame, 4, QStringLiteral("离线"), kGray);
    }

    // ---- 人体红外 ----
    if (s.pir == 1) {
        setCell(RowPir, 3, QStringLiteral("有人"), kAmber, true);
        setCell(RowPir, 4, QStringLiteral("有人活动"), kAmber, true);
    } else if (s.pir == 0) {
        setCell(RowPir, 3, QStringLiteral("无人"), kText);
        setCell(RowPir, 4, QStringLiteral("正常"), kGreen);
    } else {
        setCell(RowPir, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowPir, 4, QStringLiteral("离线"), kGray);
    }

    // ---- 雨滴（无水高电平，淋雨降低）----
    if (s.validAds) {
        const double th = SettingUtil::getDouble(QStringLiteral("alarm.rain.v"), 1.50);
        const bool wet = s.rainV < th;
        setCell(RowRain, 3, QStringLiteral("%1 V").arg(s.rainV, 0, 'f', 3),
                wet ? kAmber : kText, wet);
        setCell(RowRain, 4, wet ? QStringLiteral("检测到降雨") : QStringLiteral("干燥"),
                wet ? kAmber : kGreen);
    } else {
        setCell(RowRain, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowRain, 4, QStringLiteral("离线"), kGray);
    }

    // ---- 超声波 ----
    if (s.validDist) {
        setCell(RowDist, 3, QStringLiteral("%1 cm").arg(s.distanceCm, 0, 'f', 1), kText, true);
        setCell(RowDist, 4, QStringLiteral("测距正常"), kGreen);
    } else {
        setCell(RowDist, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowDist, 4, QStringLiteral("无回波"), kGray);
    }

    // ---- 光敏（只显示，不告警）----
    if (s.validAds) {
        setCell(RowLight, 3, QStringLiteral("%1 V").arg(s.lightV, 0, 'f', 3), kText);
        setCell(RowLight, 4, QStringLiteral("正常"), kGreen);
    } else {
        setCell(RowLight, 3, QString::fromLatin1(kOffline), kGray);
        setCell(RowLight, 4, QStringLiteral("离线"), kGray);
    }

    // ---- 可控设备：状态来自本页的开关（蜂鸣器=低电平响，LED/风扇/继电器=高电平有效）----
    renderDeviceRows();
}

void EnvView::renderDeviceRows()
{
    setCell(RowBuzzer, 3, QStringLiteral("静音"), kText);
    setCell(RowBuzzer, 4, QStringLiteral("可控"), kGray);

    setCell(RowLed, 3, m_ledOn ? QStringLiteral("点亮") : QStringLiteral("熄灭"),
            m_ledOn ? kGreen : kText, m_ledOn);
    setCell(RowLed, 4, QStringLiteral("可控"), kGray);

    setCell(RowRelay, 3, QStringLiteral("全断开"), kText);
    setCell(RowRelay, 4, QStringLiteral("可控"), kGray);

    setCell(RowFan, 3, m_fanOn ? QStringLiteral("转动") : QStringLiteral("停止"),
            m_fanOn ? kGreen : kText, m_fanOn);
    setCell(RowFan, 4, QStringLiteral("可控"), kGray);
}

// ---- 设备控制：本机模式直接写 GPIO，远程模式发指令给板子 ----
// 统一走 DataSource，这样 4 个按钮的函数体在两种机器上是同一份代码。
void EnvView::onBuzzer()
{
    DataSource* ds = DataSource::instance();
    if (!ds->isReady()) {
        LogUtil::warn("环境", QStringLiteral("蜂鸣器不可用：%1").arg(ds->statusText()));
        return;
    }
    ds->setPin(SensorBus::PinBuzzer, true);     // true = 响（极性由底层/板端处理）
    QTimer::singleShot(300, [] { DataSource::instance()->setPin(SensorBus::PinBuzzer, false); });
}

void EnvView::onLed(bool on)
{
    m_ledOn = on;
    DataSource::instance()->setPin(SensorBus::PinLed, on);
    ui->ledBtn->setText(on ? QStringLiteral("LED 开") : QStringLiteral("LED 关"));
    renderDeviceRows();
}

void EnvView::onFan(bool on)
{
    m_fanOn = on;
    DataSource::instance()->setPin(SensorBus::PinFan, on);
    ui->fanBtn->setText(on ? QStringLiteral("风扇 开") : QStringLiteral("风扇 关"));
    renderDeviceRows();
}

void EnvView::onServo()
{
    // 0° ↔ 90° 往返：每次点击都有可见动作（原来固定 90°，第二次点击看不出变化）
    const int a = DataSource::instance()->servoToggle();
    if (a == -2) {
        // 远程模式：角度只有板子知道，按钮先乐观回显（板端 servo 事件只回 ok）
        static bool at90 = false;
        at90 = !at90;
        ui->servoBtn->setText(at90 ? QStringLiteral("舵机 0°") : QStringLiteral("舵机 90°"));
        LogUtil::info("环境", QStringLiteral("已发送舵机往返指令到板端"));
        return;
    }
    if (a < 0) {
        LogUtil::warn("环境", QStringLiteral("舵机不可用（引脚未初始化）"));
        return;
    }
    ui->servoBtn->setText(a == 90 ? QStringLiteral("舵机 0°") : QStringLiteral("舵机 90°"));
    LogUtil::info("环境", QStringLiteral("舵机转到 %1°").arg(a));
}
