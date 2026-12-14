#include "playbackthread.h"
#include <QDebug>
#include <QMutex>
#include <QFileInfo>

static QMutex s_openMutex;   //保护 play()/stop() 与 run() 之间的启动竞态

PlaybackThread::PlaybackThread(QObject *parent)
    : QThread(parent),
      m_stop(false),
      m_pause(false),
      m_speed(1.0),
      m_seekReq(false),
      m_seekSec(0),
      m_fmtCtx(nullptr),
      m_codecCtx(nullptr),
      m_frame(nullptr),
      m_frameRGB(nullptr),
      m_buffer(nullptr),
      m_sws(nullptr),
      m_videoIndex(-1),
      m_width(0),
      m_height(0),
      m_duration(0),
      m_startSec(0),
      m_clockBase(0)
{
}

PlaybackThread::~PlaybackThread()
{
    stop();
    wait(3000);
}

void PlaybackThread::play(const QString &mp4Path)
{
    // 若已有播放在跑，先停掉
    stop();
    wait(3000);

    s_openMutex.lock();
    m_path = mp4Path;
    m_stop = false;
    m_pause = false;
    m_speed = 1.0;
    m_seekReq = false;
    m_seekSec = 0;
    s_openMutex.unlock();

    start();
}

void PlaybackThread::stop()
{
    s_openMutex.lock();
    m_stop = true;
    s_openMutex.unlock();
}

void PlaybackThread::setPaused(bool paused)
{
    m_pause = paused;
}

void PlaybackThread::setSpeed(double speed)
{
    if(speed <= 0)
        speed = 1.0;
    m_speed = speed;
}

void PlaybackThread::seekTo(double sec)
{
    if(sec < 0)
        sec = 0;
    if(m_duration > 0 && sec > m_duration)
        sec = m_duration;
    m_seekSec = sec;
    m_seekReq = true;
}

void PlaybackThread::run()
{
    //0、先查文件本身 —— 把"打不开"变成一句人话
    //   NAS 掉线、记录里指向的文件被删、路径映射错，都表现为 avformat_open_input
    //   返回负数；以前只有 qDebug（Windows GUI 子系统下还看不到），界面上就是
    //   "点了没反应"。现在先发 errorOccurred，让界面把原因写出来。
    if(!QFileInfo::exists(m_path))
    {
        qDebug() << "[回放] 文件不存在:" << m_path;
        emit errorOccurred(QStringLiteral("文件不在了：%1").arg(m_path));
        return;
    }

    //1、打开 mp4 文件
    m_fmtCtx = avformat_alloc_context();
    int res = avformat_open_input(&m_fmtCtx, m_path.toLocal8Bit().constData(), nullptr, nullptr);
    if(res != 0)
    {
        char errbuf[256] = {0};
        av_strerror(res, errbuf, sizeof(errbuf));
        qDebug() << "[回放] avformat_open_input fail:" << m_path << errbuf;
        emit errorOccurred(QStringLiteral("打不开视频（%1）：%2")
                           .arg(QString::fromLocal8Bit(errbuf), m_path));
        return;
    }
    res = avformat_find_stream_info(m_fmtCtx, nullptr);
    if(res != 0)
    {
        qDebug() << "[回放] avformat_find_stream_info fail";
        emit errorOccurred(QStringLiteral("读不出视频信息：%1").arg(m_path));
        avformat_close_input(&m_fmtCtx);
        return;
    }

    //2、找视频流
    m_videoIndex = -1;
    for(unsigned i = 0; i < m_fmtCtx->nb_streams; i++)
    {
        if(m_fmtCtx
                ->streams[i]->codec->codec_type == AVMEDIA_TYPE_VIDEO)
        {
            m_videoIndex = (int)i;
            break;
        }
    }
    if(m_videoIndex < 0)
    {
        qDebug() << "[回放] 找不到视频流:" << m_path;
        emit errorOccurred(QStringLiteral("这个文件里没有视频流：%1").arg(m_path));
        avformat_close_input(&m_fmtCtx);
        return;
    }

    //3、总时长
    if(m_fmtCtx->duration > 0)
        m_duration = m_fmtCtx->duration / (double)AV_TIME_BASE;
    else
        m_duration = 0;
    emit durationReady(m_duration);

    //4、打开解码器
    m_codecCtx = m_fmtCtx->streams[m_videoIndex]->codec;
    AVCodec *decoder = avcodec_find_decoder(m_codecCtx->codec_id);
    if(!decoder || avcodec_open2(m_codecCtx, decoder, nullptr) != 0)
    {
        qDebug() << "[回放] 打开解码器失败";
        emit errorOccurred(QStringLiteral("找不到可用的解码器（%1），文件可能损坏或用了不支持的编码")
                           .arg(m_path));
        avformat_close_input(&m_fmtCtx);
        return;
    }
    m_width = m_codecCtx->width;
    m_height = m_codecCtx->height;

    //5、RGB 转换环境
    m_frame = av_frame_alloc();
    m_frameRGB = av_frame_alloc();
    int numbytes = avpicture_get_size(AV_PIX_FMT_RGB32, m_width, m_height);
    m_buffer = (uint8_t*)av_malloc(numbytes);
    avpicture_fill((AVPicture *)m_frameRGB, m_buffer, AV_PIX_FMT_RGB32, m_width, m_height);
    m_sws = sws_getContext(m_width, m_height, m_codecCtx->pix_fmt,
                           m_width, m_height, AV_PIX_FMT_RGB32,
                           SWS_BICUBIC, nullptr, nullptr, nullptr);

    // 帧间隔（毫秒）：用视频自己的帧率，取不到就用 25
    double fps = av_q2d(m_fmtCtx->streams[m_videoIndex]->avg_frame_rate);
    if(fps <= 0.0001)
        fps = av_q2d(m_fmtCtx->streams[m_videoIndex]->r_frame_rate);
    if(fps <= 0.0001)
        fps = 25.0;
    double frameIntervalMs = 1000.0 / fps;

    AVPacket pkt;
    av_init_packet(&pkt);

    // 播放时钟：把"视频秒数"映射到"墙钟毫秒"。墙钟目标 = (视频秒 - m_startSec)/speed*1000 + m_clockBase
    QElapsedTimer clock;
    clock.start();
    m_startSec = 0;
    m_clockBase = 0;

    double lastSec = 0;
    double appliedSpeed = m_speed;   // 已生效的倍速，用于检测中途切速

    while(!m_stop)
    {
        // ---- 暂停：原地小睡，不推进时钟 ----
        while(m_pause && !m_stop)
        {
            msleep(30);
            // 暂停期间时钟基准跟随，恢复后不跳帧
            m_clockBase = clock.elapsed() - (qint64)((lastSec - m_startSec) / m_speed * 1000.0);
            if(m_seekReq)
                break;      // 暂停时拖进度条：跳出去处理 seek，解一帧后自然又回到暂停
        }
        if(m_stop)
            break;

        // ---- 处理跳转请求 ----
        if(m_seekReq)
        {
            m_seekReq = false;
            // 按视频流自身的 time_base 定位（原来用 -1 + AV_TIME_BASE 全局时间，
            // mkv 里流时间基不是 1/1000000，定位容易偏或不生效）
            AVRational tb = m_fmtCtx->streams[m_videoIndex]->time_base;
            int64_t target = (int64_t)(m_seekSec / av_q2d(tb));
            int sr = avformat_seek_file(m_fmtCtx, m_videoIndex, INT64_MIN, target, INT64_MAX,
                                       AVSEEK_FLAG_BACKWARD);
            if(sr < 0)
            {
                // 退一步用全局时间轴再试一次
                avformat_seek_file(m_fmtCtx, -1, INT64_MIN,
                                   (int64_t)(m_seekSec * AV_TIME_BASE), INT64_MAX,
                                   AVSEEK_FLAG_BACKWARD);
            }
            avcodec_flush_buffers(m_codecCtx);
            // 重新校准时钟
            m_startSec = m_seekSec;
            m_clockBase = clock.elapsed();
            lastSec = m_seekSec;
            appliedSpeed = m_speed;
        }

        // ---- 读一帧 ----
        if(av_read_frame(m_fmtCtx, &pkt) != 0)
        {
            // 读完整个文件
            break;
        }
        if(pkt.stream_index != m_videoIndex)
        {
            av_packet_unref(&pkt);
            continue;
        }

        // ---- 解码 ----
        int got = 0;
        avcodec_decode_video2(m_codecCtx, m_frame, &got, &pkt);
        av_packet_unref(&pkt);
        if(!got)
            continue;

        // ---- 当前帧的视频秒数 ----
        double sec;
        AVRational tb = m_fmtCtx->streams[m_videoIndex]->time_base;
        if(m_frame->pkt_pts != AV_NOPTS_VALUE)
            sec = m_frame->pkt_pts * av_q2d(tb);
        else if(m_frame->pkt_dts != AV_NOPTS_VALUE)
            sec = m_frame->pkt_dts * av_q2d(tb);
        else
            sec = lastSec + frameIntervalMs / 1000.0;
        lastSec = sec;

        // ---- 倍速切换：以当前帧秒数重设时钟基准 ----
        // 原来只改 m_speed 不重算 m_clockBase：切到高倍速时 targetMs 骤降 << now，会不 sleep
        // 地疯狂追帧（等于瞬间播完）；切低倍速又长时间 sleep 卡住。这里切速瞬间对齐基准。
        if(m_speed != appliedSpeed)
        {
            m_clockBase = clock.elapsed() - (qint64)((lastSec - m_startSec) / m_speed * 1000.0);
            appliedSpeed = m_speed;
        }

        // ---- 按播放时钟控制节奏（实现倍速） ----
        double targetMs = (sec - m_startSec) / m_speed * 1000.0 + m_clockBase;
        qint64 nowMs = clock.elapsed();
        if(targetMs - nowMs > 2)
            msleep((unsigned long)qMin<double>(targetMs - nowMs, 200));
        // 若落后太多（seek 后/卡顿），直接追帧不 sleep

        // ---- 转 RGB 发信号 ----
        sws_scale(m_sws, m_frame->data, m_frame->linesize, 0, m_frame->height,
                  m_frameRGB->data, m_frameRGB->linesize);
        QImage img(m_buffer, m_width, m_height, m_frameRGB->linesize[0], QImage::Format_RGB32);
        emit frameReady(img.copy(), sec);
    }

    if(!m_stop)
        emit playFinished();

    // ---- 释放资源 ----
    if(m_sws)       { sws_freeContext(m_sws);            m_sws = nullptr; }
    if(m_buffer)    { av_free(m_buffer);                 m_buffer = nullptr; }
    if(m_frameRGB)  { av_frame_free(&m_frameRGB);        m_frameRGB = nullptr; }
    if(m_frame)     { av_frame_free(&m_frame);           m_frame = nullptr; }
    if(m_codecCtx)  { avcodec_close(m_codecCtx);         m_codecCtx = nullptr; }
    if(m_fmtCtx)    { avformat_close_input(&m_fmtCtx);   m_fmtCtx = nullptr; }
    m_videoIndex = -1;

    qDebug() << "[回放] 线程退出:" << m_path;
}
