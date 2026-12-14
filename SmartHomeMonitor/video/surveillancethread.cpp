#include "surveillancethread.h"
#include <QDebug>
#include <QDir>
#include <QFile>

SurveillanceThread::SurveillanceThread(int channel, const QString &cameraName,
                                       const QString &savePath, int intervalMin,
                                       const QString &sourceType)
    : m_channel(channel),
      m_cameraName(cameraName),
      m_savePath(savePath),
      m_sourceType(sourceType),
      m_intervalMin(intervalMin < 1 ? 1 : intervalMin),
      m_stop(false),
      m_recordReq(false),
      m_stopRecord(false),
      m_recording(false),
      m_failed(false),
      m_inFmtCtx(nullptr),
      m_decCtx(nullptr),
      m_videoIndex(-1),
      m_pkt(nullptr),
      m_frame(nullptr),
      m_frameRGB(nullptr),
      m_bufferRGB(nullptr),
      m_rgbBytes(0),
      m_swsRGB(nullptr),
      m_width(0),
      m_height(0),
      m_outFmtCtx(nullptr),
      m_outStream(nullptr),
      m_lastPts(0),
      m_fileFrames(0)
{
    m_failed = !initDecode();
}

SurveillanceThread::~SurveillanceThread()
{
    stop();
    wait(3000);
    releaseResources();
}

void SurveillanceThread::stop()
{
    m_stop = true;
}

void SurveillanceThread::startRecord()
{
    m_recordReq = true;
}

void SurveillanceThread::stopRecord()
{
    m_stopRecord = true;
}

// 打开输入设备 + 初始化解码器 + 初始化 RGB 转换环境
// 返回 false 表示失败，m_error 里有人话原因
bool SurveillanceThread::initDecode()
{
    av_register_all();
    avdevice_register_all();

    // ---- 1. 根据 sourceType + 平台选择输入格式与 URL ----
    AVInputFormat *inFmt = nullptr;
    QByteArray    url;

    if (m_sourceType == QLatin1String("rtsp")) {
        // 网络流：交给 FFmpeg 自动探测协议，不指定输入格式
        url = m_cameraName.toUtf8();
    } else {
#ifdef Q_OS_WIN
        inFmt = av_find_input_format("dshow");
        url   = QByteArray("video=") + m_cameraName.toLocal8Bit();
#else
        inFmt = av_find_input_format("v4l2");
        url   = m_cameraName.toLocal8Bit();   // 形如 /dev/video0
#endif
    }

    if (m_cameraName.trimmed().isEmpty()) {
        m_error = QStringLiteral("摄像头设备名为空");
        return false;
    }

    // ---- 1.5 内存整理（关键）----
    // 板上 DTS 预留了 320MB CMA，普通内存区只剩 ~166MB。page cache 涨满后
    // uvcvideo 申请帧缓冲（普通页）会 OOM（dmesg: Normal free 251MB 但 free_cma 250MB）。
    // 每次启动采集前清 page cache + 压缩内存，普通空闲内存可从 ~1MB 恢复到 140MB+。
    {
        QFile f(QStringLiteral("/proc/sys/vm/drop_caches"));
        if (f.open(QIODevice::WriteOnly)) { f.write("3"); f.close(); }
        QFile g(QStringLiteral("/proc/sys/vm/compact_memory"));
        if (g.open(QIODevice::WriteOnly)) { g.write("1"); g.close(); }
        QFile m(QStringLiteral("/proc/meminfo"));
        if (m.open(QIODevice::ReadOnly)) {
            qint64 cmaFree = 0, memFree = 0;
            while (!m.atEnd()) {
                const QByteArray line = m.readLine();
                if (line.startsWith("CmaFree:")) cmaFree = line.mid(8).trimmed().split(' ').value(0).toLongLong();
                else if (line.startsWith("MemFree:")) memFree = line.mid(8).trimmed().split(' ').value(0).toLongLong();
            }
            m.close();
            qInfo() << "[通道" << m_channel << "] 内存整理后 MemFree=" << memFree << "kB CmaFree=" << cmaFree << "kB";
        }
    }

    // ---- 2. 打开输入 ----
    // 板子上限制采集分辨率与帧率：默认按摄像头最大 800x480 出帧，
    // 486MB 无 swap 的板上会触发 OOM（total-vm 210MB）
    AVDictionary* opts = nullptr;
    if (m_sourceType != QLatin1String("rtsp")) {
        // MJPG 压缩格式：两路 UVC 同时采集时 YUYV 未压缩会 USB 带宽不足(-28 ENOSPC)
        // MJPG 带宽约 1/10；不强制分辨率（不同型号支持不同）。录像直存 MJPG，无需重编码。
        av_dict_set(&opts, "input_format", "mjpeg", 0);
        av_dict_set(&opts, "video_size", "320x240", 0);
        av_dict_set(&opts, "framerate", "10", 0);
        av_dict_set(&opts, "buffers", "1", 0);   // 单缓冲：进一步降低 vmalloc 需求
    }
    int res = avformat_open_input(&m_inFmtCtx, url.constData(), inFmt, &opts);
    av_dict_free(&opts);
    if (res != 0 || !m_inFmtCtx) {
        m_error = QStringLiteral("打开设备失败(res=%1)：%2").arg(res).arg(QString::fromUtf8(url));
        qWarning() << "[通道" << m_channel << "]" << m_error;
        return false;
    }

    // ---- 3. 探测流信息 + 找视频流 ----
    res = avformat_find_stream_info(m_inFmtCtx, nullptr);
    if (res < 0) {
        m_error = QStringLiteral("探测流信息失败(res=%1)").arg(res);
        releaseResources();
        return false;
    }

    m_videoIndex = -1;
    for (unsigned i = 0; i < m_inFmtCtx->nb_streams; ++i) {
        if (m_inFmtCtx->streams[i]->codec->codec_type == AVMEDIA_TYPE_VIDEO) {
            m_videoIndex = (int)i;
            break;
        }
    }
    if (m_videoIndex < 0) {
        m_error = QStringLiteral("找不到视频流");
        releaseResources();
        return false;
    }

    // ---- 4. 打开解码器 ----
    m_decCtx = m_inFmtCtx->streams[m_videoIndex]->codec;
    AVCodec *decoder = avcodec_find_decoder(m_decCtx->codec_id);
    if (!decoder || avcodec_open2(m_decCtx, decoder, nullptr) != 0) {
        m_error = QStringLiteral("打开解码器失败");
        releaseResources();
        return false;
    }

    m_width  = m_decCtx->width;
    m_height = m_decCtx->height;
    if (m_width <= 0 || m_height <= 0) {
        m_error = QStringLiteral("视频分辨率无效(%1x%2)").arg(m_width).arg(m_height);
        releaseResources();
        return false;
    }

    // ---- 5. 分配帧与转换环境 ----
    m_pkt      = av_packet_alloc();
    m_frame    = av_frame_alloc();
    m_frameRGB = av_frame_alloc();

    // 显示帧降采样：板上屏幕 480x272，用 400x240 显示帧（数据量降到 1/4，消除 UI 积压延迟）
    const int dispW = 400;
    const int dispH = (m_height * dispW / m_width) & ~1;   // 保持宽高比且偶数

    m_rgbBytes = av_image_get_buffer_size(AV_PIX_FMT_RGB32, dispW, dispH, 1);
    m_bufferRGB = (uint8_t*)av_malloc(m_rgbBytes);
    if (!m_pkt || !m_frame || !m_frameRGB || !m_bufferRGB) {
        m_error = QStringLiteral("分配帧缓冲失败");
        releaseResources();
        return false;
    }

    av_image_fill_arrays(m_frameRGB->data, m_frameRGB->linesize,
                         m_bufferRGB, AV_PIX_FMT_RGB32, dispW, dispH, 1);
    m_dispW = dispW;
    m_dispH = dispH;

    m_swsRGB = sws_getContext(m_width, m_height, m_decCtx->pix_fmt,
                              dispW, dispH, AV_PIX_FMT_RGB32,
                              SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_swsRGB) {
        m_error = QStringLiteral("创建像素格式转换器失败");
        releaseResources();
        return false;
    }

    qInfo() << "[通道" << m_channel << "] 初始化成功:" << m_width << "x" << m_height;
    return true;
}

// 按时间戳生成一个新的 mkv 文件路径
QString SurveillanceThread::makeRecordPath()
{
    QString dir = m_savePath;
    if (dir.isEmpty())
        dir = QDir::currentPath();
    QDir().mkpath(dir);

    m_fileStartTime = QDateTime::currentDateTime();
    m_fileFrames    = 0;
    const QString ts  = m_fileStartTime.toString("yyyyMMdd_HHmmss");
    return dir + "/ch" + QString::number(m_channel) + "_" + ts + ".mkv";
}

// 开始录像：把输入视频流（MJPG）参数拷到 MKV 输出流，直存压缩帧
bool SurveillanceThread::startMjpegRecording()
{
    if (m_recording)
        return true;

    m_currentPath = makeRecordPath();

    // MKV（matroska）：MP4 的 movenc 对 MJPEG 支持有缺陷（实测 fourcc 写成 mp4v、
    // 时长错成 0.09s），AVI 又按 time_base 反推帧率导致 1000fps；MKV 逐包保留墙钟
    // 时间戳，时长/帧率都正确（板端实测 30 帧/1.43s 全解码成功）。
    int res = avformat_alloc_output_context2(&m_outFmtCtx, nullptr, "matroska",
                                             m_currentPath.toLocal8Bit().constData());
    if (res < 0 || !m_outFmtCtx) {
        qWarning() << "[通道" << m_channel << "] 创建 MKV 输出上下文失败(res=" << res << ")";
        return false;
    }

    m_outStream = avformat_new_stream(m_outFmtCtx, nullptr);
    if (!m_outStream) {
        avformat_free_context(m_outFmtCtx);
        m_outFmtCtx = nullptr;
        return false;
    }

    AVStream *in = m_inFmtCtx->streams[m_videoIndex];
    res = avcodec_parameters_copy(m_outStream->codecpar, in->codecpar);
    if (res < 0) {
        qWarning() << "[通道" << m_channel << "] 拷贝编码参数失败(res=" << res << ")";
        avformat_free_context(m_outFmtCtx);
        m_outFmtCtx = nullptr;
        m_outStream = nullptr;
        return false;
    }
    m_outStream->codecpar->codec_tag = 0;
    // 时间基 1/1000：直接拿墙钟毫秒当 pts，回放时长与真实录制一致
    m_outStream->time_base = AVRational{1, 1000};
    // 帧率提示（MKV 逐包带时间戳，实际节奏按 pts 走；这里只给播放器一个合理默认）
    m_outStream->avg_frame_rate = in->avg_frame_rate;
    m_outStream->r_frame_rate   = in->r_frame_rate;
    if (m_outStream->avg_frame_rate.num <= 0 || m_outStream->avg_frame_rate.den <= 0)
        m_outStream->avg_frame_rate = AVRational{30, 1};
    if (m_outStream->r_frame_rate.num <= 0 || m_outStream->r_frame_rate.den <= 0)
        m_outStream->r_frame_rate = AVRational{30, 1};

    res = avio_open(&m_outFmtCtx->pb, m_currentPath.toLocal8Bit().constData(), AVIO_FLAG_WRITE);
    if (res < 0) {
        qWarning() << "[通道" << m_channel << "] 打开输出文件失败:" << m_currentPath;
        avformat_free_context(m_outFmtCtx);
        m_outFmtCtx = nullptr;
        m_outStream = nullptr;
        return false;
    }

    res = avformat_write_header(m_outFmtCtx, nullptr);
    if (res < 0) {
        qWarning() << "[通道" << m_channel << "] 写 MKV 头失败(res=" << res << ")";
        avio_close(m_outFmtCtx->pb);
        avformat_free_context(m_outFmtCtx);
        m_outFmtCtx = nullptr;
        m_outStream = nullptr;
        return false;
    }

    m_recording   = true;
    m_fileStartTime = QDateTime::currentDateTime();
    m_fileFrames  = 0;
    m_recTimer.start();
    m_lastPts     = 0;
    emit recordStateChanged(m_channel, true);
    qInfo() << "[通道" << m_channel << "] 开始录像:" << m_currentPath;
    return true;
}

void SurveillanceThread::stopMjpegRecording()
{
    if (!m_recording)
        return;

    if (m_outFmtCtx) {
        av_write_trailer(m_outFmtCtx);
        if (m_outFmtCtx->pb)
            avio_close(m_outFmtCtx->pb);
        avformat_free_context(m_outFmtCtx);
        m_outFmtCtx = nullptr;
        m_outStream = nullptr;
    }

    const QString startTime = m_fileStartTime.toString("yyyy-MM-dd HH:mm:ss");
    const QString endTime   = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
    qInfo() << "[通道" << m_channel << "] 停止录像:" << m_currentPath << "帧数" << m_fileFrames;
    emit fileCreated(m_channel, m_currentPath, startTime, endTime);

    m_currentPath.clear();
    m_recording = false;
    emit recordStateChanged(m_channel, false);
}

void SurveillanceThread::releaseResources()
{
    if (m_swsRGB)   { sws_freeContext(m_swsRGB);  m_swsRGB = nullptr; }
    if (m_bufferRGB){ av_free(m_bufferRGB);        m_bufferRGB = nullptr; }
    if (m_frameRGB) { av_frame_free(&m_frameRGB);  m_frameRGB = nullptr; }
    if (m_frame)    { av_frame_free(&m_frame);     m_frame = nullptr; }
    if (m_pkt)      { av_packet_free(&m_pkt);      m_pkt = nullptr; }
    if (m_decCtx)   { avcodec_close(m_decCtx);     m_decCtx = nullptr; }
    if (m_inFmtCtx) { avformat_close_input(&m_inFmtCtx); m_inFmtCtx = nullptr; }
    if (m_outFmtCtx){ avformat_free_context(m_outFmtCtx); m_outFmtCtx = nullptr; }
}

void SurveillanceThread::run()
{
    if (m_failed) {
        qWarning() << "[通道" << m_channel << "] 初始化失败，线程退出：" << m_error;
        return;
    }

    // 默认只采集+显示。录像期间把摄像头 MJPG 压缩帧直存 MKV（几乎零开销），
    // 不做 H264 重编码（软编只有 ~1.6fps 会卡死画面）。

    while (!m_stop) {
        // ---- 录像状态机：开始 ----
        if (m_recordReq) {
            m_recordReq = false;
            if (!m_recording)
                startMjpegRecording();
        }
        // ---- 录像状态机：停止 ----
        if (m_stopRecord) {
            m_stopRecord = false;
            stopMjpegRecording();
        }

        if (av_read_frame(m_inFmtCtx, m_pkt) != 0) {
            // 断流/拔摄像头：等待重连，不闪退
            msleep(200);
            continue;
        }

        if (m_pkt->stream_index == m_videoIndex) {
            // 关键坑：av_interleaved_write_frame 会把 packet 交给 muxer 并 unref/改写
            // pts、dts，之后同一个 m_pkt 再拿去 avcodec_decode_video2 就解不出帧
            // （画面卡在点录像的最后一帧）。所以先 clone 一份专供录像，显示始终用原始包。
            AVPacket *recPkt = nullptr;
            if (m_recording && m_outFmtCtx && m_outStream)
                recPkt = av_packet_clone(m_pkt);

            int got = 0;
            avcodec_decode_video2(m_decCtx, m_frame, &got, m_pkt);
            if (got) {
                // 转 RGB 显示（10fps 采集，每帧都显示即可，无需再降帧）
                sws_scale(m_swsRGB, m_frame->data, m_frame->linesize, 0, m_height,
                          m_frameRGB->data, m_frameRGB->linesize);
                QImage img(m_bufferRGB, m_dispW, m_dispH,
                           m_frameRGB->linesize[0], QImage::Format_RGB32);
                emit toImg(m_channel, img.copy());
            }

            // 写录像：用 clone 出来的包，pts 取墙钟毫秒（与 time_base 1/1000 对应）
            if (recPkt) {
                qint64 ms = m_recTimer.elapsed();
                if (ms <= m_lastPts)
                    ms = m_lastPts + 1;
                recPkt->pts          = ms;
                recPkt->dts          = ms;
                recPkt->duration     = 0;
                recPkt->stream_index = m_outStream->index;
                av_interleaved_write_frame(m_outFmtCtx, recPkt);   // 内部已 unref 数据
                av_packet_free(&recPkt);
                m_lastPts = ms;
                m_fileFrames++;
            }
        }
        av_packet_unref(m_pkt);
    }

    // 线程退出时若还在录像，收尾
    stopMjpegRecording();

    releaseResources();
    qInfo() << "[通道" << m_channel << "] 线程退出";
}
