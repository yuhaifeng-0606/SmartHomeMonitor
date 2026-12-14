#ifndef SURVEILLANCETHREAD_H
#define SURVEILLANCETHREAD_H

#include <QThread>
#include <QImage>
#include <QString>
#include <QDateTime>
#include <QElapsedTimer>

extern "C"
{
#include "libavcodec/avcodec.h"
#include "libavdevice/avdevice.h"
#include "libavformat/avformat.h"
#include "libswscale/swscale.h"
#include "libavutil/imgutils.h"
}

/*
 * 采集线程（每路一个，互不干扰）
 *
 * 采集流水线：
 *   FrameSource(V4L2/dshow/RTSP) ──解码──▶ 原始帧 ──▶ RGB(QImage) ──信号──▶ 界面
 *                              └─▶ 录像：压缩包(MJPG) 直存 MKV（不重编码）
 *
 * 录像为什么直存 MJPG 而不是重编码 H264：
 *   i.MX6ULL 是 528MHz 单核，软件 H264 编码实测只有 ~1.6fps，而且编码跑在采集
 *   线程里会把显示一起卡死（实测 5s 只出 8 帧）。摄像头本身就输出 MJPG 压缩帧，
 *   直接 mux 进 mp4 几乎零开销，录像期间显示不受影响。
 *
 * 线程状态机：init → run(采集→显示 + 录像直存) → stop
 *   m_stop 为 volatile bool，实例独立，多路互不干扰。
 */
class SurveillanceThread : public QThread
{
    Q_OBJECT
public:
    // channel: 通道 1~4
    // cameraName: local=V4L2 设备路径(/dev/video0) 或 dshow 设备名；rtsp=rtsp://...
    // sourceType: "local"(本地摄像头) / "rtsp"(网络流)
    // savePath: 录像存储目录（不写 eMMC，指向 /mnt/nas 或 U 盘）
    // intervalMin: 分片间隔(分钟)（手动录像未启用分片，保留参数）
    SurveillanceThread(int channel, const QString &cameraName,
                       const QString &savePath, int intervalMin,
                       const QString &sourceType = QStringLiteral("local"));
    ~SurveillanceThread() override;

    void run() override;         // 采集→显示→录像直存 主循环
    bool initDecode();           // 打开设备 + 初始化解码/转换环境（返回是否成功）
    void stop();                 // 请求停止（置 m_stop）
    void startRecord();          // 请求开始手动录像（下一帧起直存 MJPG 到 mp4）
    void stopRecord();           // 请求停止手动录像（写尾帧 + 关闭文件）

    int  channel() const { return m_channel; }
    bool failed() const { return m_failed; }
    QString errorString() const { return m_error; }

signals:
    // 把一帧画面发给界面（带通道号）
    void toImg(int channel, QImage img);
    // 一个录像文件落盘完成（通道、mkv 路径、开始/结束时间），供 controller 写 t_record
    void fileCreated(int channel, const QString &filePath,
                     const QString &startTime, const QString &endTime);
    // 录像状态变化（供界面更新按钮状态）
    void recordStateChanged(int channel, bool recording);

private:
    // 按时间戳生成一个新的 mkv 文件路径
    QString makeRecordPath();

    // 开始录像：建 MKV 输出上下文 + 拷贝输入流参数（MJPG 直存）
    bool startMjpegRecording();

    // 停止录像：写尾帧 + 关文件 + emit fileCreated
    void stopMjpegRecording();

    // 释放 run() 中分配的所有 FFmpeg 资源（线程退出 / 析构共用）
    void releaseResources();

    int     m_channel;
    QString m_cameraName;
    QString m_savePath;
    QString m_sourceType;
    int     m_intervalMin;

    volatile bool m_stop;
    volatile bool m_recordReq;   // 请求开始录像
    volatile bool m_stopRecord;  // 请求停止录像
    volatile bool m_recording;   // 正在录像中
    bool    m_failed;
    QString m_error;

    // FFmpeg 输入/解码
    AVFormatContext *m_inFmtCtx;    // 输入封装上下文
    AVCodecContext  *m_decCtx;      // 解码器上下文
    int              m_videoIndex;

    // 帧缓冲
    AVPacket *m_pkt;
    AVFrame  *m_frame;              // 解码出的原始帧
    AVFrame  *m_frameRGB;           // RGB 帧（显示）
    uint8_t  *m_bufferRGB;
    int       m_rgbBytes;
    struct SwsContext *m_swsRGB;

    int  m_width;
    int  m_height;
    int  m_dispW = 0;
    int  m_dispH = 0;

    // 录像直存（MJPG → MKV）
    AVFormatContext *m_outFmtCtx;   // 输出封装上下文（MKV）
    AVStream        *m_outStream;   // 输出视频流（MJPG）
    QDateTime        m_fileStartTime;
    QElapsedTimer    m_recTimer;    // 录像墙钟计时（毫秒，作 pts）
    qint64           m_lastPts;
    QString          m_currentPath;
    int              m_fileFrames;
};

#endif // SURVEILLANCETHREAD_H
