#include "alarmview.h"
#include "ui_alarmview.h"
#include "controller/alarmcontroller.h"
#include "core/logutil.h"
#include "core/datasource.h"
#include "net/remoteclient.h"
#include "core/iconprovider.h"
#include "view/screenfit.h"
#include "view/rangedialog.h"
#include "view/msgbox.h"

#include <QDebug>
#include <QMessageBox>

AlarmView::AlarmView(QWidget* parent)
    : QWidget(parent), ui(new Ui::AlarmView)
{
    ui->setupUi(this);

    // 小屏：工具栏 7 个元素挤 390px 会裁掉"模拟触发"的"发"字，压缩其余元素
    if (ScreenFit::isSmallScreen()) {
        ui->toolbarLabel->setStyleSheet(QStringLiteral("font-size:13px;font-weight:bold;color:#ffffff;"));
        ui->typeLabel->setStyleSheet(QStringLiteral("color:#8a95ad;"));
        ui->statusLabel->setStyleSheet(QStringLiteral("color:#8a95ad;"));
        ui->typeCombo->setMinimumWidth(48);
        ui->typeCombo->setMaximumWidth(52);
        ui->statusCombo->setMinimumWidth(48);
        ui->statusCombo->setMaximumWidth(52);
        // 刷新只留图标（文字"刷新"占宽度）
        ui->btnRefresh->setText(QString());
        ui->btnRefresh->setMinimumWidth(30);
        ui->btnRefresh->setMaximumWidth(30);
        // 7 列按内容给足宽度，左右拖动看完整内容（详情/时间列加宽，避免长文案截断）
        ui->alarmTable->setColumnHidden(3, false);
        ui->alarmTable->setColumnHidden(6, false);
        ScreenFit::enableTableHScroll(ui->alarmTable, {40, 60, 220, 36, 150, 64, 60});
    }
    if (!ScreenFit::isSmallScreen()) {
        ui->alarmTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        ui->alarmTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    }


    // 按钮图标
    ui->btnRefresh->setIcon(IconProvider::icon("refresh"));
    ui->btnHandle->setIcon(IconProvider::icon("save", QColor("#ffffff")));
    ui->btnMisfire->setIcon(IconProvider::icon("stop"));
    ui->btnDelete->setIcon(IconProvider::icon("stop", QColor("#ffffff")));
    ui->btnDeleteRange->setIcon(IconProvider::icon("stop", QColor("#ffffff")));
    const QSize sz(16, 16);
    ui->btnRefresh->setIconSize(sz);
    ui->btnHandle->setIconSize(sz);
    ui->btnMisfire->setIconSize(sz);
    ui->btnDelete->setIconSize(sz);
    ui->btnDeleteRange->setIconSize(sz);

    // 按时段批量删除：遮罩式时间段选择框（linuxfb 下不能开顶层窗口）
    m_rangeDlg = new RangeDialog(this);
    connect(m_rangeDlg, &RangeDialog::rangeConfirmed,
            this, &AlarmView::onDeleteRangeConfirmed);

    // 删除二次确认：也用页面内遮罩（QMessageBox 是顶层窗口，linuxfb 下会崩）
    m_confirm = new MsgBox(this);
    connect(m_confirm, &MsgBox::confirmed, this, &AlarmView::onConfirmDelete);
    connect(m_confirm, &MsgBox::cancelled, this, [this] { m_pendingId = 0; });

    connect(ui->btnRefresh,  &QPushButton::clicked, this, &AlarmView::refresh);
    connect(ui->typeCombo,   QOverload<int>::of(&QComboBox::currentIndexChanged), this, &AlarmView::refresh);
    connect(ui->statusCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &AlarmView::refresh);
    connect(ui->btnHandle,   &QPushButton::clicked, this, &AlarmView::onHandle);
    connect(ui->btnMisfire,  &QPushButton::clicked, this, &AlarmView::onMisfire);
    connect(ui->btnDelete,   &QPushButton::clicked, this, &AlarmView::onDelete);
    connect(ui->btnDeleteRange, &QPushButton::clicked, this, &AlarmView::onDeleteRange);

    refresh();
}

AlarmView::~AlarmView()
{
    delete ui;
}

void AlarmView::refresh()
{
    AlarmController* ac = AlarmController::instance();

    // 类型：combo index → type code（0=全部）
    static const QStringList typeCodes = { "", "smoke", "fire", "pir", "motion", "rain", "device_off" };
    const QString type = typeCodes.value(ui->typeCombo->currentIndex());
    // 状态：combo index → status（0=全部）
    const int status = ui->statusCombo->currentIndex() - 1;

    m_rows = ac->alarms(type, status, 200);
    qInfo() << "[报警刷新] typeCombo idx=" << ui->typeCombo->currentIndex()
            << "type=" << type << "statusCombo idx=" << ui->statusCombo->currentIndex()
            << "status=" << status << "rows=" << m_rows.size();

    // 批量填充前关闭刷新和排序：528MHz 单核上逐项 setItem 很慢（168 项会卡 1 秒）
    ui->alarmTable->setUpdatesEnabled(false);
    ui->alarmTable->setSortingEnabled(false);
    ui->alarmTable->setRowCount(m_rows.size());
    for (int i = 0; i < m_rows.size(); ++i) {
        const AlarmRow& a = m_rows[i];
        ui->alarmTable->setItem(i, 0, new QTableWidgetItem(QString::number(a.id)));
        ui->alarmTable->setItem(i, 1, new QTableWidgetItem(a.typeText()));
        ui->alarmTable->setItem(i, 2, new QTableWidgetItem(a.detail));
        ui->alarmTable->setItem(i, 3, new QTableWidgetItem(a.channelId > 0 ? QString::number(a.channelId) : "-"));
        ui->alarmTable->setItem(i, 4, new QTableWidgetItem(a.createTime));
        ui->alarmTable->setItem(i, 5, new QTableWidgetItem(a.statusText()));
        ui->alarmTable->setItem(i, 6, new QTableWidgetItem(a.handleBy));
    }
    ui->alarmTable->setUpdatesEnabled(true);
    ui->statLabel->setText(QStringLiteral("共 %1 条").arg(m_rows.size()));
}

void AlarmView::onHandle()
{
    const int row = ui->alarmTable->currentRow();
    if (row < 0 || row >= m_rows.size()) return;
    AlarmController::instance()->handle(m_rows[row].id, 2, QString());
    refresh();
}

void AlarmView::onMisfire()
{
    const int row = ui->alarmTable->currentRow();
    if (row < 0 || row >= m_rows.size()) return;
    AlarmController::instance()->handle(m_rows[row].id, 3, QString());
    refresh();
}

void AlarmView::onDelete()
{
    const int row = ui->alarmTable->currentRow();
    if (row < 0 || row >= m_rows.size()) return;

    const AlarmRow& a = m_rows[row];
    m_pendingId = a.id;
    m_confirm->showConfirm(
        QStringLiteral("删除报警"),
        QStringLiteral("%1\n%2\n\n删除后不可恢复").arg(a.typeText()).arg(a.detail),
        QStringLiteral("删 除"), QStringLiteral("取 消"));
}

void AlarmView::onConfirmDelete()
{
    if (m_pendingId <= 0) return;
    const int id = m_pendingId;
    m_pendingId = 0;

    // ★ 远程模式：板端库才是"真身"，本地只是镜像。
    //   不把删除发给板端的话，下次同步又会把这条拉回来 ——
    //   用户看到的现象就是"删了又自己回来了"，非常费解。
    if (DataSource::instance()->isRemote())
        RemoteClient::instance()->deleteAlarm(id);

    if (AlarmController::instance()->remove(id))
        refresh();
}

// ---- 按时段批量删除 ----
void AlarmView::onDeleteRange()
{
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime begin(QDate::currentDate(), QTime(0, 0));
    m_rangeDlg->open(QStringLiteral("按时段删除报警"), begin, now,
                     [](const QDateTime& b, const QDateTime& e) {
                         return AlarmController::instance()->countRange(
                             b.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                             e.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
                     });
}

void AlarmView::onDeleteRangeConfirmed(const QDateTime& b, const QDateTime& e)
{
    const QString bs = b.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const QString es = e.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    // 远程模式：板端删掉同一时间段，本地再删镜像行（否则同步会拉回来）
    if (DataSource::instance()->isRemote())
        RemoteClient::instance()->deleteAlarmRange(bs, es);

    const int n = AlarmController::instance()->removeRange(bs, es);
    if (n < 0) {
        LogUtil::warn("报警", QStringLiteral("按时段删除失败：%1")
                                .arg(AlarmController::instance()->lastError()));
        return;
    }
    LogUtil::info("报警", QStringLiteral("按时段删除报警 %1 条（%2 ~ %3）").arg(n).arg(bs).arg(es));
    refresh();
}
