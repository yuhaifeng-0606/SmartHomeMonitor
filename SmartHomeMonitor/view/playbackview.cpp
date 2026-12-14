#include "playbackview.h"
#include "ui_playbackview.h"
#include "video/playbackthread.h"
#include "model/recordmodel.h"
#include "view/screenfit.h"
#include "view/rangedialog.h"
#include "view/msgbox.h"
#include "core/logutil.h"
#include "core/datasource.h"
#include "core/iconprovider.h"
#include "core/storagepath.h"      // 板端 /mnt/nas/... → 本机共享目录路径（§3.6）
#include "net/remoteclient.h"
#include "core/syncserver.h"       // 板端本机删除 → 广播给 PC（两端口径一致）

#include <QSlider>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QShowEvent>
#include <QColor>

namespace {

QString fmtTime(double sec)
{
    if (sec < 0)
        sec = 0;
    const int total = (int)(sec + 0.5);
    return QStringLiteral("%1:%2")
            .arg(total / 60, 2, 10, QChar('0'))
            .arg(total % 60, 2, 10, QChar('0'));
}

} // namespace

PlaybackView::PlaybackView(QWidget* parent)
    : QWidget(parent), ui(new Ui::PlaybackView), m_thread(nullptr), m_duration(0),
      m_userSeeking(false), m_paused(false)
{
    ui->setupUi(this);

    // 小屏：顶部工具条占比压小，左侧列表加宽（4 列全保留可左右拖），控制区拆两行
    if (ScreenFit::isSmallScreen()) {
        ui->toolbarLabel->setStyleSheet(QStringLiteral("font-size:14px;font-weight:bold;color:#ffffff;"));
        ui->filterLabel->setStyleSheet(QStringLiteral("color:#8a95ad;"));
        ui->channelCombo->setMinimumWidth(52);
        ui->channelCombo->setMaximumWidth(58);
        ui->btnRefresh->setMinimumWidth(66);
        ScreenFit::enableTableHScroll(ui->recordTable, {40, 170, 80, 60});
        ui->btnPlay->setMinimumWidth(52);
        ui->btnPause->setMinimumWidth(52);
        ui->btnStop->setMinimumWidth(52);
        ui->speedCombo->setMinimumWidth(56);
        ui->speedCombo->setMaximumWidth(68);
        // 进度条要能手指拖：默认 6px 槽 + 16px 圆点，隔着手指出不去，
        // 加大到 8px 槽 + 24px 圆点（触控最小 24px）
        ui->progressSlider->setMinimumHeight(26);
        ui->progressSlider->setStyleSheet(QStringLiteral(
            "QSlider::groove:horizontal{background:#262d42;height:8px;border-radius:4px;}"
            "QSlider::sub-page:horizontal{background:#2f6bff;border-radius:4px;}"
            "QSlider::handle:horizontal{background:#2f6bff;width:24px;height:24px;"
            "margin:-8px 0;border-radius:12px;}"));
    }
    if (!ScreenFit::isSmallScreen()) {
        ui->recordTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    }
    ui->speedCombo->setCurrentIndex(1);
    // 进度条范围固定 0~1000（=0~100%）。原来没设 range，默认 0~99，setValue(0~1000) 会被截断，进度乱跳
    ui->progressSlider->setRange(0, 1000);
    ui->progressSlider->setSingleStep(10);
    ui->progressSlider->setPageStep(100);

    // "播放"改成"重新播放"：点一下从头播（原来的"播放"实际也是重头播，名字误导）
    ui->btnPlay->setText(QStringLiteral("重新播放"));

    // 拖动进度条：按下时冻结自动更新，松手才真正 seek。
    // 原来完全没接 sliderPressed/Released，滑块被播放回调每帧按回去，等于拖不动。
    connect(ui->progressSlider, &QSlider::sliderPressed, this, [this]() {
        m_userSeeking = true;
    });
    connect(ui->progressSlider, &QSlider::sliderReleased, this, [this]() {
        m_userSeeking = false;
        if (!m_thread || m_duration <= 0)
            return;
        const double sec = m_duration * ui->progressSlider->value() / 1000.0;
        m_thread->seekTo(sec);
        ui->timeLabel->setText(QStringLiteral("%1 / %2").arg(fmtTime(sec), fmtTime(m_duration)));
    });

    // 倍速联动（只保留 0.5 / 1.0 / 2.0）
    connect(ui->speedCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) {
        applySpeed();
    });

    // 控制按钮图标
    ui->btnPlay->setIcon(IconProvider::icon("play", QColor("#ffffff")));
    ui->btnPause->setIcon(IconProvider::icon("pause"));
    ui->btnStop->setIcon(IconProvider::icon("stop"));
    ui->btnRefresh->setIcon(IconProvider::icon("refresh"));
    const QSize sz(16, 16);
    ui->btnPlay->setIconSize(sz);
    ui->btnPause->setIconSize(sz);
    ui->btnStop->setIconSize(sz);
    ui->btnRefresh->setIconSize(sz);

    m_thread = new PlaybackThread(this);
    connect(m_thread, &PlaybackThread::frameReady, this, &PlaybackView::onFrame);
    connect(m_thread, &PlaybackThread::durationReady, this, &PlaybackView::onDuration);
    connect(m_thread, &PlaybackThread::errorOccurred, this, &PlaybackView::onPlayError);
    connect(m_thread, &PlaybackThread::playFinished, this, [this]() {
        m_paused = true;
        updatePauseButton(true);     // 播完显示"播放"，再点就是重新播放
        ui->timeLabel->setText(QStringLiteral("%1 / %1").arg(fmtTime(m_duration)));
    });

    // ★ 板端录完新片，PC 必须自己知道（2026-12-08 修）
    //   同步是 RemoteClient 干的活，但它只写库不发通知 —— 以前要手动点
    //   "刷新列表"才看得见新记录，用户就以为"两端不同步"。
    if (DataSource::instance()->isRemote()) {
        connect(RemoteClient::instance(), &RemoteClient::recordsSynced,
                this, &PlaybackView::refreshList);
    }

    connect(ui->btnPlay,    &QPushButton::clicked, this, &PlaybackView::onPlayClicked);
    connect(ui->btnPause,   &QPushButton::clicked, this, &PlaybackView::onPauseClicked);
    connect(ui->btnStop,    &QPushButton::clicked, this, &PlaybackView::onStopClicked);
    connect(ui->btnRefresh, &QPushButton::clicked, this, &PlaybackView::refreshList);
    connect(ui->btnDelete,  &QPushButton::clicked, this, &PlaybackView::onDelete);

    // 按时段批量删除（遮罩式时间段选择框）
    m_rangeDlg = new RangeDialog(this);
    connect(m_rangeDlg, &RangeDialog::rangeConfirmed,
            this, &PlaybackView::onDeleteRangeConfirmed);
    connect(ui->btnDeleteRange, &QPushButton::clicked, this, &PlaybackView::onDeleteRange);

    // 删除二次确认：页面内遮罩（QMessageBox 是顶层窗口，linuxfb 下会崩）
    m_confirm = new MsgBox(this);
    connect(m_confirm, &MsgBox::confirmed, this, &PlaybackView::onConfirmDelete);
    connect(m_confirm, &MsgBox::cancelled, this, [this] {
        m_pendingId = 0;
        m_pendingPath.clear();
    });

    connect(ui->channelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PlaybackView::refreshList);

    refreshList();
}

PlaybackView::~PlaybackView()
{
    if (m_thread) {
        m_thread->stop();
        m_thread->wait(2000);
    }
    delete ui;
}

void PlaybackView::refreshList()
{
    m_rows.clear();
    RecordModel rm;
    const int ch = ui->channelCombo->currentIndex();   // 0=全部
    m_rows = rm.list(ch, 200);

    ui->recordTable->setRowCount(m_rows.size());
    int missing = 0;
    for (int i = 0; i < m_rows.size(); ++i) {
        const RecordRow& r = m_rows[i];

        // ★ 状态列以前写死"已就绪"（2026-12-08 修）
        //   文件早被删掉、NAS 掉线、路径映射不上，列表照样说"已就绪"，
        //   用户点播放才发现毫无反应。这里真去查一次文件。
        const QString local = StoragePath::localize(r.path);
        const bool here = !r.path.isEmpty() && QFileInfo::exists(local);
        if (!here) ++missing;

        ui->recordTable->setItem(i, 0, new QTableWidgetItem(QString::number(r.channelNo)));
        ui->recordTable->setItem(i, 1, new QTableWidgetItem(r.startTime));
        ui->recordTable->setItem(i, 2, new QTableWidgetItem(r.sizeText()));
        QTableWidgetItem* st = new QTableWidgetItem(here ? QStringLiteral("已就绪")
                                                         : QStringLiteral("文件缺失"));
        if (!here)
            st->setForeground(QColor("#ff8a8a"));
        ui->recordTable->setItem(i, 3, st);
    }

    // 空表 / 全都播不了时，把原因直接写在画面上，别让人白点
    const bool playing = (m_thread && m_thread->isRunning());
    if (m_rows.isEmpty()) {
        ui->playLabel->setPixmap(QPixmap());
        ui->playLabel->setText(QStringLiteral("暂无录像记录"));
    } else if (missing == m_rows.size() && !playing) {
        ui->playLabel->setPixmap(QPixmap());
        ui->playLabel->setText(QStringLiteral("%1 条记录的文件都不在了\n"
                                              "PC：检查 D:/Graduation_project/SmartHomeData/record\n"
                                              "板端：检查 /mnt/nas 是否还挂着").arg(missing));
    }
}

void PlaybackView::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    refreshList();       // 每次进页面重刷一遍：板端刚录的那条才看得到
}

void PlaybackView::onPlayClicked()
{
    const int row = ui->recordTable->currentRow();
    if (row < 0 || row >= m_rows.size()) {
        LogUtil::warn("回放", "未选中录像");
        ui->playLabel->setPixmap(QPixmap());
        ui->playLabel->setText(QStringLiteral("请先在左边选一条录像"));
        return;
    }
    // ★ 路径映射（DESIGN §3.6）：远程模式下记录里存的是板端路径
    //   /mnt/nas/record/ch1_xxx.mkv，而那个挂载点在板子上映射的就是本机共享目录，
    //   所以这里换成本机真实路径（D:/Graduation_project/SmartHomeData/record/...）直接播 —— 零拷贝。
    //   换不出来就按原路径播（本机模式 / 没配 nasLocal 的情况）。
    const QString path = StoragePath::localize(m_rows[row].path);

    // ★ 文件不在就不启动线程（2026-12-08 加）
    //   以前这里直接 play()，线程里 avformat_open_input 失败后静默 return，
    //   界面永远停在"正在播放 …"，看起来就是"按钮没反应"。
    if (!QFileInfo::exists(path)) {
        LogUtil::warn("回放", QStringLiteral("文件不存在：%1（记录里是 %2）")
                                .arg(path, m_rows[row].path));
        ui->playLabel->setPixmap(QPixmap());
        ui->playLabel->setText(QStringLiteral("文件不在了\n%1\n"
                                              "（PC 端看共享目录；板端看 /mnt/nas）").arg(path));
        return;
    }

    LogUtil::info("回放", QStringLiteral("重新播放：%1%2")
                  .arg(path)
                  .arg(path != m_rows[row].path
                       ? QStringLiteral("（板端路径已映射到本机共享目录）")
                       : QString()));

    m_userSeeking = false;
    m_paused = false;
    updatePauseButton(false);
    ui->progressSlider->setValue(0);
    ui->timeLabel->setText(QStringLiteral("00:00 / %1").arg(fmtTime(m_duration)));
    ui->playLabel->setPixmap(QPixmap());
    ui->playLabel->setText(QStringLiteral("正在播放 ..."));

    m_thread->play(path);            // play() 内部先 stop+wait，再从头播
    applySpeed();                    // play() 会把倍速重置成 1.0，补回下拉框选中的值
}

void PlaybackView::onPauseClicked()
{
    if (!m_thread)
        return;
    if (!m_thread->isRunning()) {    // 还没播 / 已播完 → 当作重新播放
        onPlayClicked();
        return;
    }
    m_paused = !m_paused;
    m_thread->setPaused(m_paused);
    updatePauseButton(m_paused);
}

void PlaybackView::updatePauseButton(bool paused)
{
    ui->btnPause->setText(paused ? QStringLiteral("播放") : QStringLiteral("暂停"));
    ui->btnPause->setIcon(paused ? IconProvider::icon("play", QColor("#ffffff"))
                                 : IconProvider::icon("pause"));
}

double PlaybackView::currentSpeed() const
{
    const double rates[3] = { 0.5, 1.0, 2.0 };
    const int idx = ui->speedCombo->currentIndex();
    return (idx >= 0 && idx < 3) ? rates[idx] : 1.0;
}

void PlaybackView::applySpeed()
{
    if (m_thread)
        m_thread->setSpeed(currentSpeed());
}

void PlaybackView::onStopClicked()
{
    if (m_thread) {
        m_thread->stop();
        m_paused = false;
        updatePauseButton(false);
        ui->progressSlider->setValue(0);
        ui->timeLabel->setText(QStringLiteral("00:00 / %1").arg(fmtTime(m_duration)));
        ui->playLabel->setPixmap(QPixmap());
        ui->playLabel->setText(QStringLiteral("已停止"));
    }
}

void PlaybackView::onDelete()
{
    const int row = ui->recordTable->currentRow();
    if (row < 0 || row >= m_rows.size()) {
        LogUtil::warn("回放", "未选中录像");
        return;
    }
    const RecordRow& r = m_rows[row];
    m_pendingId   = r.id;
    m_pendingPath = r.path;

    m_confirm->showConfirm(
        QStringLiteral("删除录像"),
        QStringLiteral("通道 %1  %2\n同时删除对应文件，不可恢复")
            .arg(r.channelNo).arg(r.startTime),
        QStringLiteral("删 除"), QStringLiteral("取 消"));
}

void PlaybackView::onConfirmDelete()
{
    if (m_pendingId <= 0) return;
    const int id = m_pendingId;
    const QString path = m_pendingPath;
    m_pendingId = 0;
    m_pendingPath.clear();

    // 先停播（正在放这条的话），再删记录 + 文件
    if (m_thread && m_thread->isRunning())
        onStopClicked();

    // 远程模式：文件在板子的 /mnt/nas 上，本机 QFile::remove 一定失败，
    // 必须让板端删（SyncServer 会连文件一起删），本地只删镜像行。
    const bool remote = DataSource::instance()->isRemote();
    if (remote)
        RemoteClient::instance()->deleteRecord(id);

    RecordModel rm;
    if (rm.remove(id)) {
        // 本机模式才真去删文件；远程模式下这条路径属于板子，删不了也没必要删
        if (!remote && !path.isEmpty())
            QFile::remove(path);
        LogUtil::info("回放", QStringLiteral("删除录像 #%1：%2").arg(id).arg(path));

        // ★ 板端本机删除后广播：不广播的话 PC 端列表会残留这条（两页不同步），
        //   且文件已被删，PC 上显示"文件缺失"。
        if (!remote)
            SyncServer::instance()->broadcastRecordDeleted({ id });
    }
    refreshList();
}

// ---- 按时段批量删除 ----
void PlaybackView::onDeleteRange()
{
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime begin(QDate::currentDate(), QTime(0, 0));
    m_rangeDlg->open(QStringLiteral("按时段删除录像"), begin, now,
                     [](const QDateTime& b, const QDateTime& e) {
                         RecordModel rm;
                         return rm.countRange(
                             b.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                             e.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
                     });
}

void PlaybackView::onDeleteRangeConfirmed(const QDateTime& b, const QDateTime& e)
{
    const QString bs = b.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const QString es = e.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    // 正在播的那条可能就在区间内，先停播，避免删文件时还被占用
    if (m_thread && m_thread->isRunning())
        onStopClicked();

    // 远程模式：板端删同一时间段（连文件），本地只删镜像行
    const bool remote = DataSource::instance()->isRemote();
    if (remote)
        RemoteClient::instance()->deleteRecordRange(bs, es);

    RecordModel rm;
    const QList<int> before = remote ? QList<int>() : rm.allIds();   // 删前快照
    const QStringList paths = rm.removeRange(bs, es);
    int fileOk = 0;
    if (!remote) {
        for (const QString& p : paths) {
            if (p.isEmpty()) continue;
            if (QFile::remove(p)) ++fileOk;
            else LogUtil::warn("回放", QStringLiteral("文件删除失败：%1").arg(p));
        }

        // 广播被删 id（板端本机时段删 → PC 端镜像行跟着删）
        const QList<int> after = rm.allIds();
        QList<int> gone;
        for (int x : before)
            if (!after.contains(x)) gone.append(x);
        if (!gone.isEmpty())
            SyncServer::instance()->broadcastRecordDeleted(gone);
    }
    LogUtil::info("回放", QStringLiteral("按时段删除录像 %1 条（%2 ~ %3），文件删除 %4 个")
                            .arg(paths.size()).arg(bs).arg(es).arg(fileOk));
    refreshList();
}

void PlaybackView::onFrame(const QImage& img, double sec)
{
    ui->playLabel->setPixmap(QPixmap::fromImage(img));
    ui->playLabel->setText(QString());
    if (m_duration > 0) {
        ui->progressSlider->setEnabled(true);
        if (!m_userSeeking)          // 用户正在拖：别抢滑块
            ui->progressSlider->setValue((int)(sec / m_duration * 1000));
        ui->timeLabel->setText(QStringLiteral("%1 / %2")
            .arg(fmtTime(sec), fmtTime(m_duration)));
    }
}

void PlaybackView::onDuration(double sec)
{
    m_duration = sec;
    ui->progressSlider->setEnabled(true);
    ui->progressSlider->setValue(0);
    ui->timeLabel->setText(QStringLiteral("00:00 / %1").arg(fmtTime(sec)));
}

// 播放线程失败：把原因写到画面正中，并把按钮恢复成"可再播"的状态
void PlaybackView::onPlayError(const QString& msg)
{
    m_paused = true;
    updatePauseButton(true);
    m_duration = 0;
    ui->progressSlider->setValue(0);
    ui->progressSlider->setEnabled(false);
    ui->timeLabel->setText(QStringLiteral("00:00 / 00:00"));
    ui->playLabel->setPixmap(QPixmap());
    ui->playLabel->setText(QStringLiteral("播放失败\n%1").arg(msg));
    LogUtil::warn("回放", QStringLiteral("播放失败：%1").arg(msg));
}
