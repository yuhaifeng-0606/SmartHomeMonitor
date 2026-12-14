#include "monitorcontroller.h"
#include "video/surveillancethread.h"
#include "model/recordmodel.h"
#include "core/logutil.h"
#include "core/storagepath.h"      // 录像落点（§3.6：NAS 优先，别写 eMMC）

#include <QFileInfo>

MonitorController::MonitorController()
{
    // 启动时把所有通道的 enable 置 0：上次异常退出（崩溃/OOM）会把 enable=1 持久化到数据库，
    // 重新登录后会误显示"已开"但线程根本没起来。线程不跨进程存活，所以启动即全关。
    for (int ch = 1; ch <= 4; ++ch) {
        m_model.setEnabled(ch, false);
    }
}

MonitorController* MonitorController::instance()
{
    static MonitorController* s = nullptr;
    if (!s) s = new MonitorController();
    return s;
}

void MonitorController::destroy()
{
    if (MonitorController* c = MonitorController::instance())
        c->stopAll();
}

QList<MonitorChannelInfo> MonitorController::channels()
{
    return m_model.listAll();
}

MonitorChannelInfo MonitorController::channel(int channelNo)
{
    MonitorChannelInfo info;
    m_model.findByChannelNo(channelNo, &info);
    return info;
}

bool MonitorController::isEnabled(int channelNo)
{
    return m_model.isEnabled(channelNo);
}

bool MonitorController::isConfigured(int channelNo)
{
    const MonitorChannelInfo info = channel(channelNo);
    return !info.cameraName.trimmed().isEmpty() && !info.videoDir.trimmed().isEmpty();
}

bool MonitorController::saveChannel(int channelNo, const QString& sourceType,
                                    const QString& cameraName, const QString& videoDir,
                                    const QString& imageDir, int intervalMin)
{
    const bool ok = m_model.saveChannel(channelNo, sourceType, cameraName, videoDir, imageDir, intervalMin);
    m_lastError = m_model.lastError();
    return ok;
}

bool MonitorController::setEnabled(int channelNo, bool enabled)
{
    if (enabled) {
        if (!isConfigured(channelNo)) {
            m_lastError = QStringLiteral("通道%1 未配置（摄像头名/存储目录为空）").arg(channelNo);
            return false;
        }
        // 单路模式：i.MX6ULL 的 CMA 占 327MB、32 位 vmalloc 空间不足，两路同时采集会 OOM。
        // 开新通道前先关掉其他所有通道。
        for (int other = 1; other <= 4; ++other) {
            if (other != channelNo && m_model.isEnabled(other)) {
                m_model.setEnabled(other, false);
                stopThread(other);
                emit channelStateChanged(other, false);
            }
        }
        if (m_threads.contains(channelNo) && m_threads[channelNo]->isRunning()) {
            return true;   // 已在采
        }
        m_model.setEnabled(channelNo, true);
        if (!startThread(channelNo, channel(channelNo))) {
            m_model.setEnabled(channelNo, false);   // 启动失败回滚状态
            return false;
        }
    } else {
        m_model.setEnabled(channelNo, false);
        stopThread(channelNo);
    }
    emit channelStateChanged(channelNo, enabled);
    return true;
}

bool MonitorController::toggleRecord(int channelNo)
{
    SurveillanceThread* t = m_threads.value(channelNo, nullptr);
    if (!t || !t->isRunning())
        return false;
    if (m_recordingSet.contains(channelNo))
        t->stopRecord();
    else
        t->startRecord();
    return true;
}

bool MonitorController::isRecording(int channelNo) const
{
    return m_recordingSet.contains(channelNo);
}

bool MonitorController::startThread(int channelNo, const MonitorChannelInfo& info)
{
    if (m_threads.contains(channelNo)) {
        stopThread(channelNo);
    }

    // ★ 录像目录：数据库里没填就交给 StoragePath（§3.6 三级落点 NAS → U 盘 → 本机）。
    //   原来空着会落到 QDir::currentPath()，板端就是从哪启动往哪写，可能直接写 eMMC。
    QString recDir = info.videoDir.trimmed();
    if (recDir.isEmpty())
        recDir = StoragePath::recordDir();

    SurveillanceThread* t = new SurveillanceThread(
        channelNo, info.cameraName, recDir, info.intervalMin, info.sourceType);

    if (t->failed()) {
        LogUtil::error("监控", QStringLiteral("通道%1 启动失败：%2").arg(channelNo).arg(t->errorString()));
        m_lastError = t->errorString();
        delete t;
        emit channelStateChanged(channelNo, false);
        return false;   // 让调用方知道启动失败（未接摄像头的通道不能显示"启动成功"）
    }

    // 帧画面转发给界面（跨线程排队连接，自动）
    connect(t, &SurveillanceThread::toImg, this, &MonitorController::toImg);

    // 录像状态转发 + 维护本控制器状态
    connect(t, &SurveillanceThread::recordStateChanged, this,
            [this](int ch, bool rec) {
        if (rec) m_recordingSet.insert(ch); else m_recordingSet.remove(ch);
        emit recordStateChanged(ch, rec);
    });

    // 分片转封装完成 → 写 t_record
    connect(t, &SurveillanceThread::fileCreated, this, [this]
            (int ch, const QString& mp4Path, const QString& startTime, const QString& endTime) {
        RecordModel rm;
        const int size = (int)QFileInfo(mp4Path).size();
        if (rm.add(ch, mp4Path, startTime, endTime, size))
            emit recordCreated(ch, mp4Path);
    });

    // 线程结束自清理（不阻塞）
    connect(t, &QThread::finished, t, &QObject::deleteLater);

    m_threads.insert(channelNo, t);
    t->start();

    LogUtil::info("监控", QStringLiteral("通道%1 启动采集：%2").arg(channelNo).arg(info.cameraName));
    return true;
}

void MonitorController::stopThread(int channelNo)
{
    if (!m_threads.contains(channelNo))
        return;
    SurveillanceThread* t = m_threads.take(channelNo);
    if (t) {
        m_recordingSet.remove(channelNo);
        t->stop();       // 先置 m_stop
        t->wait(3000);   // 等线程退出回收，避免野指针
        if (t->isRunning()) {
            // 超时未退，强制终止兜底
            t->terminate();
            t->wait();
        }
        t->deleteLater();
    }
    LogUtil::info("监控", QStringLiteral("通道%1 停止采集").arg(channelNo));
}

void MonitorController::stopAll()
{
    const QList<int> keys = m_threads.keys();
    for (int no : keys)
        stopThread(no);
}
