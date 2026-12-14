#ifndef PLAYBACKTHREAD_H
#define PLAYBACKTHREAD_H

#include <QThread>
#include <QImage>
#include <QString>
#include <QElapsedTimer>

extern "C"
{
#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"
#include "libswscale/swscale.h"
#include "libavutil/avutil.h"
}

/*
 * mp4 回放线程：
 * 打开 mp4 文件 → 解码视频流 → 转 RGB → 逐帧发信号给界面
 * 支持：暂停/恢复、倍速(0.5/1/2/4)、拖动进度条跳转(seek)、停止
 */
class PlaybackThread : public QThread
{
    Q_OBJECT
public:
    explicit PlaybackThread(QObject *parent = nullptr);
    ~PlaybackThread();

    // 打开 mp4 并开始播放（会先停掉上一次播放）
    void play(const QString &mp4Path);
    // 停止播放并退出线程
    void stop();
    // 暂停/恢复
    void setPaused(bool paused);
    // 设置倍速（0.5 / 1 / 2 / 4）
    void setSpeed(double speed);
    // 跳转到指定秒数
    void seekTo(double sec);

    bool isPaused() const { return m_pause; }

signals:
    // 解出一帧（img: 画面, sec: 该帧在视频中的秒数）
    void frameReady(const QImage &img, double sec);
    // 视频总时长（秒）
    void durationReady(double sec);
    // 播放到结尾
    void playFinished();
    // ★ 打不开/解不了要能说话（2026-12-08 加）：
    //   以前失败只 qDebug，界面永远停在"正在播放 … / 00:00"，用户以为按钮没反应。
    void errorOccurred(const QString &msg);

protected:
    void run();

private:
    QString m_path;             //当前播放的 mp4 路径

    volatile bool m_stop;       //停止标志
    volatile bool m_pause;      //暂停标志
    volatile double m_speed;    //倍速
    volatile bool m_seekReq;    //是否请求跳转
    volatile double m_seekSec;  //跳转目标秒数

    AVFormatContext *m_fmtCtx;  //解封装上下文
    AVCodecContext  *m_codecCtx;//解码器上下文
    AVFrame         *m_frame;   //解码出的原始帧
    AVFrame         *m_frameRGB;//RGB 帧
    uint8_t         *m_buffer;  //RGB 缓冲
    struct SwsContext *m_sws;   //YUV→RGB 转换器
    int m_videoIndex;           //视频流索引
    int m_width, m_height;      //视频宽高
    double m_duration;          //视频总时长（秒）
    double m_startSec;          //本次时钟基准对应的视频秒数（用于倍速计时）
    qint64 m_clockBase;         //时钟基准（毫秒）
};

#endif // PLAYBACKTHREAD_H
