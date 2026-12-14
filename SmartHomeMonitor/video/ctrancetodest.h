#ifndef CTRANCETODEST_H
#define CTRANCETODEST_H

#include <QString>

extern "C"
{
    #include "libavcodec/avcodec.h"       //编解码库
    #include "libavdevice/avdevice.h"     //输入输出设备，读取摄像头的
    #include "libavfilter/avfilter.h"     //音视频滤镜库，进行音视频处理和编辑
    #include "libavformat/avformat.h"     //文件格式和协议库
    #include "libavutil/avutil.h"         //音视频处理
    #include "libswresample/swresample.h" //音频重采样
    #include "libswscale/swscale.h"       //图像进行格式转换
}
class CTranceToDest
{
public:
    CTranceToDest();
    //注册
    void registerTrance();  //注册
    int openFileGetStream(const QString& srcFile); //打开源h264文件找到视频流
    int initTrance(const QString& destFile);  //转码初始工作
    void tranceToDest(); //转码操作

    /*
     * 设置“真实帧率”（转封装时用它把帧号换算成时间）
     *   h264 裸流里没有时间戳，只能靠帧率反推；帧率错了时长就会错。
     *   真实帧率 = 该文件的总帧数 / 该文件实际录制的秒数。
     *   不调用时默认 25 fps（保持原有行为）。
     */
    void setFrameRate(double fps);
    double frameRate() const { return m_fps; }
private:
    AVFormatContext *pformat,*pformatdest;   //视频上下文封装结构体   源：pformat    目标：pformatdest
    int video_index;
    AVStream *newStream;  //目标文件的流
    AVPacket *pkt;      //码流数据
    int framecount;  //帧数
    double m_fps;    //真实帧率（默认 25）
    QString m_srcFile;   //源h264完整路径
    QString m_destFile;  //输出mp4完整路径
};

#endif // CTRANCETODEST_H

