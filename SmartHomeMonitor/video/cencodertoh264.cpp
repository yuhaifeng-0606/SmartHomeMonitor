#include "cencodertoh264.h"
#include <QDebug>

CEncoderToH264::CEncoderToH264()
    : poutformat(nullptr),
      pformatContext(nullptr),
      newStream(nullptr),
      pcoderContext(nullptr),
      pencoder(nullptr),
      pkt(nullptr),
      pkt_index(-1),
      width(0),
      height(0),
      m_opened(false)
{
    this->pkt = av_packet_alloc();
    av_register_all();
}

CEncoderToH264::~CEncoderToH264()
{
    if(m_opened)
    {
        writeTailer();
    }
    if(this->pkt)
    {
        av_packet_free(&this->pkt);
        this->pkt = nullptr;
    }
}

void CEncoderToH264::getWidthHight(int w, int h)
{
    this->width = w;
    this->height = h;
}

void CEncoderToH264::close()
{
    if(this->pformatContext)
    {
        avformat_free_context(this->pformatContext);
        this->pformatContext = nullptr;
    }
    this->pcoderContext = nullptr;
    this->newStream = nullptr;
    this->poutformat = nullptr;
    this->pencoder = nullptr;
    this->pkt_index = -1;
    this->m_opened = false;
}

bool CEncoderToH264::initEncode(const QString &filePath)
{
    // 若已打开，先关闭旧的
    if(m_opened)
    {
        writeTailer();
    }

    // 宽高未设置则无法编码
    if(this->width <= 0 || this->height <= 0)
    {
        qDebug() << "CEncoderToH264: 宽高未设置，无法初始化编码器";
        return false;
    }

    //2、猜想格式（根据 .h264 扩展名匹配 h264 编码器）
    this->poutformat = av_guess_format(nullptr, filePath.toLocal8Bit().constData(), nullptr);
    if(nullptr == this->poutformat)
    {
        qDebug() << "av_guess_format ....fail";
        return false;
    }

    //3、生成文件
    this->pformatContext = avformat_alloc_context();
    this->pformatContext->oformat = this->poutformat;

    int res = avio_open(&this->pformatContext->pb, filePath.toLocal8Bit().constData(), AVIO_FLAG_WRITE);
    if(res < 0)
    {
        qDebug() << "avio_open....fail, path=" << filePath;
        avformat_free_context(this->pformatContext);
        this->pformatContext = nullptr;
        return false;
    }

    //4、新建视频流
    this->newStream = avformat_new_stream(this->pformatContext, nullptr);
    if(nullptr == this->newStream)
    {
        qDebug() << "avformat_new_stream fail";
        return false;
    }

    //5、设置编码器上下文参数
    this->pcoderContext = this->newStream->codec;
    this->pcoderContext->width = this->width;
    this->pcoderContext->height = this->height;
    this->pcoderContext->time_base = {1, 25};
    this->pcoderContext->bit_rate = 4000000;
    this->pcoderContext->framerate = {25, 1};
    this->pcoderContext->gop_size = 20;
    this->pcoderContext->qmax = 51;
    this->pcoderContext->qmin = 10;
    this->pcoderContext->max_b_frames = 0;
    this->pcoderContext->pix_fmt = AV_PIX_FMT_YUV420P;
    this->pcoderContext->codec_type = AVMEDIA_TYPE_VIDEO;
    this->pcoderContext->codec_id = poutformat->video_codec;

    //6、查找编码器
    this->pencoder = avcodec_find_encoder(this->pcoderContext->codec_id);
    if(nullptr == this->pencoder)
    {
        qDebug() << "avcodec_find_encoder fail (codec_id=" << this->pcoderContext->codec_id << ")";
        return false;
    }

    //7、打开编码器
    AVDictionary *opts = nullptr;
    av_dict_set(&opts, "preset", "veryfast", 0);
    av_dict_set(&opts, "tune", "zerolatency", 0);
    av_dict_set(&opts, "b", "4M", 0);
    av_dict_set(&opts, "rc_buffer_size", "4M", 0);
    av_dict_set(&opts, "rc_initial_buffer_size", "2M", 0);

    res = avcodec_open2(this->pcoderContext, this->pencoder, &opts);
    av_dict_free(&opts);
    if(res != 0)
    {
        qDebug() << "avcodec_open2 fail, res=" << res;
        return false;
    }

    //8、写入头部信息
    res = avformat_write_header(this->pformatContext, nullptr);
    if(res < 0)
    {
        qDebug() << "avformat_write_header fail";
        return false;
    }

    this->m_opened = true;
    qDebug() << "CEncoderToH264: 已打开 h264 文件 " << filePath;
    return true;
}

//编码过程  AVFrame->AVPacket
void CEncoderToH264::EncoderFrameToH264(AVFrame *pictureYUV)
{
    if(!m_opened)
        return;

    pictureYUV->pts = ++this->pkt_index; //0 1 2 3 4 5 ...

    int res = avcodec_send_frame(this->pcoderContext, pictureYUV);
    if(res != 0)
    {
        // 发送失败不打印（每帧都打会刷屏）
        return;
    }

    while(true)
    {
        res = avcodec_receive_packet(this->pcoderContext, this->pkt);
        if(res == AVERROR_EOF || res == AVERROR(EAGAIN) || res == AVERROR(EINVAL))
        {
            break;
        }
        if(res < 0)
            break;

        av_interleaved_write_frame(this->pformatContext, this->pkt);
        av_packet_unref(this->pkt);
    }
}

void CEncoderToH264::writeTailer()
{
    if(!m_opened)
        return;

    // 把缓冲区滞留的帧压出来
    int res = avcodec_send_frame(this->pcoderContext, nullptr);
    while(res == 0)
    {
        res = avcodec_receive_packet(this->pcoderContext, this->pkt);
        if(res == AVERROR_EOF || res == AVERROR(EAGAIN))
            break;
        if(res < 0)
            break;
        av_interleaved_write_frame(this->pformatContext, this->pkt);
        av_packet_unref(this->pkt);
    }

    // 写入尾帧
    av_write_trailer(this->pformatContext);

    // avio_close 必须调用：把 AVIO 缓冲区没写满的数据刷到硬盘
    if(this->pformatContext->pb)
    {
        avio_close(this->pformatContext->pb);
    }

    qDebug() << "CEncoderToH264: 已关闭 h264 文件";

    // 释放资源
    close();
}
