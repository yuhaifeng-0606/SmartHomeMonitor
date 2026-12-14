#ifndef CENCODERTOH264_H
#define CENCODERTOH264_H

#include <QString>

extern "C"
{
#include "libavcodec/avcodec.h"
#include "libavdevice/avdevice.h"
#include "libavfilter/avfilter.h"
#include "libavformat/avformat.h"
#include "libswresample/swresample.h"
#include "libswscale/swscale.h"
}

class CEncoderToH264
{
public:
    CEncoderToH264();
    ~CEncoderToH264();

    //编码的初始化（filePath: 输出的 h264 文件完整路径）
    bool initEncode(const QString &filePath);
    //编码的过程（把一帧 YUV420P 编码成 h264 并写入文件）
    void EncoderFrameToH264(AVFrame *pictureYUV);
    //写入尾针并关闭当前文件（结束一个分片）
    void writeTailer();
    //获取宽度和高度
    void getWidthHight(int width, int hight);

private:
    // 关闭并释放当前编码器/文件资源（不写尾针，供切换分片时复用）
    void close();

    AVOutputFormat *poutformat;     //输出格式
    AVFormatContext *pformatContext;//音视频的上下文封装结构体
    AVStream *newStream;            //新的视频流
    AVCodecContext* pcoderContext;  //编码器上下文封装结构体
    AVCodec *pencoder;              //编码器
    AVPacket *pkt;                  //用来接收码流数据
    int pkt_index;
    int width,height;               //编码器宽度和高度

    bool m_opened;                  //当前是否已打开一个文件
};

#endif // CENCODERTOH264_H
