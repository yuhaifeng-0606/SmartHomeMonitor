#ifndef MONITORCONTROLLER_H
#define MONITORCONTROLLER_H

// ============================================================
//  MonitorController —— 监控通道编排（controller 层，单例）
//
//  夹在界面和 model 之间，额外负责采集线程的生命周期：
//    setEnabled(no, true)  → 读配置 → new SurveillanceThread → start
//    setEnabled(no, false) → stop + wait + 释放
//
//  线程约定：
//    · 采集线程在后台跑，帧画面经 toImg 信号转发给界面（Qt 自动排队连接）
//    · 分片转封装完成经 fileCreated 信号写 t_record
//    · 线程退出先置 m_stop 再 wait()，避免野指针
// ============================================================

#include <QObject>
#include <QImage>
#include <QMap>
#include <QSet>

#include "model/monitorchannelmodel.h"

class SurveillanceThread;

class MonitorController : public QObject
{
    Q_OBJECT
public:
    static MonitorController* instance();
    static void destroy();

    // ---- 读 ----
    QList<MonitorChannelInfo> channels();
    MonitorChannelInfo channel(int channelNo);
    bool isEnabled(int channelNo);
    // 该路配好了没：有摄像头名 + 有视频目录
    bool isConfigured(int channelNo);

    // ---- 写 ----
    bool saveChannel(int channelNo, const QString& sourceType,
                     const QString& cameraName, const QString& videoDir,
                     const QString& imageDir, int intervalMin);
    bool setEnabled(int channelNo, bool enabled);

    // 手动录像：toggle 某一路（采集中才有效）；isRecording 返回该路是否在录
    bool toggleRecord(int channelNo);
    bool isRecording(int channelNo) const;

    // 停止全部采集线程（程序退出用）
    void stopAll();

    QString lastError() const { return m_lastError; }

signals:
    // 转发采集线程的帧画面给界面
    void toImg(int channel, QImage img);
    // 一路的采集状态变了（running: 是否在采）
    void channelStateChanged(int channel, bool running);
    // 有新录像文件生成
    void recordCreated(int channelNo, const QString& path);
    // 某一路录像状态变化
    void recordStateChanged(int channel, bool recording);

private:
    MonitorController();
    Q_DISABLE_COPY(MonitorController)

    bool startThread(int channelNo, const MonitorChannelInfo& info);
    void stopThread(int channelNo);

    MonitorChannelModel m_model;
    QMap<int, SurveillanceThread*> m_threads;
    QSet<int> m_recordingSet;    // 正在录像的通道集合
    QString m_lastError;
};

#endif // MONITORCONTROLLER_H
