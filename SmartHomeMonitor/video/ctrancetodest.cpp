#include "ctrancetodest.h"
#include <QDebug>
#include <cmath>
/*
 * 1、把纯的h264裸流数据（只有视频数据）（你们视频+音频），重新拆包打包成MP4的标准
 *    文件（带有格式 时间戳  能让播放器正常播放 -----转码
 * 不改变编码格式 h264
 * 解码过程---编码过程---但是不重新编码
 * 只改变容器格式.h264---mp4
 * 流程：
 *     源文件：save.h264----解封装---avpacket ----解码过程
 *            ---时间戳修正+转换（FFMPEG-API函数）
 *            ---写入到目标文件中（mp4)----编码（不是重新做编码 而是修正时间戳）
 *     目标文件：写入头部---写入帧---写入尾帧
 * 转码 = 解码 + 编码
 *
*/
CTranceToDest::CTranceToDest()
{
    registerTrance();
    video_index = -1;  //0：视频 1：音频  -1：说明没有媒体格式存在
    pformat = nullptr;
    pformatdest = nullptr;
    newStream = nullptr;
    pkt = nullptr;
    framecount = 0;
    m_fps = 25.0;    //默认 25fps（不调用 setFrameRate 时保持原行为）
    m_srcFile = "";
    m_destFile = "";

}

// 设置真实帧率（0.1 ~ 240 之间才接受，其余一律忽略）
void CTranceToDest::setFrameRate(double fps)
{
    if(fps > 0.1 && fps < 240.0)
        m_fps = fps;
}

void CTranceToDest::registerTrance()
{
    //注册组件  注册所有编解码器、封装容器、协议等等  FFMPEG使用前必须注册 相当于“开机启动”
    av_register_all();

}
/**打开h264文件，查找文件流  解码过程  ---h264文件--  avpacket  写入到文件中
 * @brief CTranceToDest::openFileGetStream
 * @return
 */
int CTranceToDest::openFileGetStream(const QString& srcFile)  //解封装H264文件中avpacket 过程
{
    this->m_srcFile = srcFile;
    //1、解码操作，输入源文件   源文件上下文封装结构体   源文件  准备工作
    pformat = avformat_alloc_context();//源文件 上下文封装结构体
    //1、打开视频 直接打开h264源文件
    int res = avformat_open_input(&pformat, srcFile.toUtf8().constData(), nullptr, nullptr);
    if(res !=0 )
    {
        qDebug() << "avformat_open_input fail:" << srcFile;
        return -1;
    }
    else {
        qDebug() << "avformat_open_input sucess";
    }
    //2、查找流媒体数据   //
    res = avformat_find_stream_info(pformat,nullptr);
    if(res !=0 )
    {
        qDebug() << "avformat_find_stream_info fail";
        return -1;
    }
    else {
        qDebug() << "avformat_find_stream_info sucess";
    }
    //3、查找流媒体数据  一个文件可以包含：视频流 音频流 字幕流  我们只需要视频流
    for(int i=0;i<pformat->nb_streams;i++)  //nb_streams   视频   音频    字幕
    {
        if(pformat->streams[i]->codec->codec_type == AVMEDIA_TYPE_VIDEO)   //i = 0  视频流是保存在第一个元素
        {
            video_index = i;
            break;
        }
    }
    //
    if(video_index == -1)
    {
        qDebug() << "avformat_open_input find video fail";
        return -1;
    }
    else {
        qDebug() << "avformat_open_input find video sucess";
    }
    return 0;
}
/**初始化输出mp4,,目标内容 test.mp4   编码过程
 * @brief CTranceToDest::initTrance
 * @return
 *目标：创建一个空的test1.mp4文件，准备写入数据
 */
int CTranceToDest::initTrance(const QString& destFile)
{
    this->m_destFile = destFile;
    pkt = av_packet_alloc();  //初始化  开空间

    //1、猜测格式  mp4
    AVOutputFormat *poutformat;  //输出格式  mp3  mov  avi
    poutformat = av_guess_format(nullptr,destFile.toUtf8().constData(),nullptr);//生成文件的名字
    if(poutformat == nullptr)
    {
        qDebug() << "av_guess_format fail";
        return -1;
    }
    //2、输出文件（目标文件）封装格式上下文结构体设置输出格式
    pformatdest = avformat_alloc_context();   //目标文件上下文封装结构  新的视频
    pformatdest->oformat = poutformat;
    //3、打开文件流，输出文件流
    int res = avio_open(&pformatdest->pb,destFile.toUtf8().constData(),AVIO_FLAG_WRITE);//bin
    if(res == 0)
    {
        qDebug() << "avio_open sucess";
    }
    else {
        qDebug() << "avio_open fail:" << destFile;
        return -1;
    }
    //4、新建视频流
    newStream =  avformat_new_stream(pformatdest,nullptr);  //save.h264  --》 test.MP4
    if(nullptr != newStream)
    {
        qDebug() << "avformat_new_stream sucess";
    }
    else {
        qDebug() << "avformat_new_stream fail";
        return -1;
    }
    //5、复制编码参数 参数设置  codecpar:编解码器的参数
    /*参数2：h264视频相关参数
     * 参数1：目标文件的视频相关参数 test1.mp4
     * avcodec_parameters_copy(新流参数, 旧流参数);
     * 宽度和高度编码格式（H264）完全不变 这就是转封装
    */
    res = avcodec_parameters_copy(newStream->codecpar,pformat->streams[video_index]->codecpar);
    if( res == 0)
    {
        qDebug() << "avcodec_parameters_copy sucess";
    }
    else {
        qDebug() << "avcodec_parameters_copy fail";
        return -1;
    }
    //6、设置目标流的时间基与帧率
    /* 这一步很关键：
     *   源 h264 裸流没有时间戳，我们只能按“帧号 × 1/真实帧率”造时间戳。
     *   这里把目标流的时间基固定成 1/1000（毫秒刻度），
     *   并把真实帧率写进 mp4 头部（avg_frame_rate / r_frame_rate），
     *   这样播放器读到的帧率、时长才和实际录制一致。
     *   必须在 avformat_write_header 之前设置，muxer 才会采用。
     */
    newStream->time_base = AVRational{1, 1000};
    if(m_fps > 0.1 && m_fps < 240.0)
    {
        AVRational fr = AVRational{(int)(m_fps * 1000.0 + 0.5), 1000};
        newStream->avg_frame_rate    = fr;
        newStream->r_frame_rate      = fr;
    }

    //7、写入头部文件信息  开始写test1.mp4 文件  MP4必须有文件头，播放器才能识别到
    res = avformat_write_header(pformatdest,nullptr);
    if( res == 0)
    {
        qDebug() << "avformat_write_header sucess";
    }
    else {
        qDebug() << "avformat_write_header fail";
        return -1;
    }
    return 0;
}
/**逐帧转封装
 * @brief CTranceToDest::tranceToDest
 */
void CTranceToDest::tranceToDest()   //pformat---save.h264 源   pformatdest---test.mp4 目标
{
  //pformat h264文件上下文封装结构体
    //从h.264读取一帧数据--》存入AVPacket pkt中
    framecount = 0;

    /* 目标流时间基（initTrance 里设为 1/1000 秒）与“真实帧率”
     *   h264 裸流不存时间，只能按“帧号 ÷ 帧率”把帧号换算成时间；
     *   帧率必须是真实帧率（= 该文件总帧数 ÷ 该文件实际录制秒数），
     *   否则 mp4 时长会被压缩（真实 14fps 却按 25fps 算，60s 只剩 34s）。
     */
    const int64_t tickPerSec = (newStream->time_base.num > 0)
                               ? (int64_t)newStream->time_base.den / newStream->time_base.num
                               : 1000;
    const double  reffps     = (m_fps > 0.1 && m_fps < 240.0) ? m_fps : 25.0;
    qDebug() << "[转封装] 真实帧率 =" << reffps << "fps";

    while(av_read_frame(pformat,pkt)==0)  // 解封装   码流数据放在avpacket   pformat：源 h264  pkt
    {
        if(pkt->stream_index != video_index) //只处理视频流 如果不是视频流回头  习惯 video_index=0
        {
            continue;
        }

        bool needRescale = false;   // 时间戳是否还需做“源时间基 → 目标时间基”的换算
        qDebug() << "第" << framecount << "帧";
        //MP4时间戳，公式：时间戳 = 帧数 × 帧间隔
        if(pkt->pts == AV_NOPTS_VALUE)  // h264 里的 packet 没有时间戳（裸流不存时间）
        {
            // 时间戳 = 帧号 ÷ 真实帧率，再换算成目标时间基（1/1000 秒）
            // 例：真实 14.25fps → 第 10 帧 = 10/14.25 ≈ 0.7017s = 702（毫秒刻度）
            pkt->pts      = (int64_t)llround(framecount * (double)tickPerSec / reffps);
            //解码时间基=显示时间基:没有B帧   直播的时候
            pkt->dts      = pkt->pts;
            //一帧持续的时间
            pkt->duration = (int64_t)llround((double)tickPerSec / reffps);

            qDebug() << "  造时间戳 pts=" << pkt->pts << " duration=" << pkt->duration;

        }
        /*
         *  样的情况可能发生在一些特殊的情况下，比如在某些容器格式中，帧的显示时间戳（PTS）可能会在解码时间戳（DTS）之前。
         * 这通常不符合常规情况下的时间戳顺序，可能是由于容器或编码器的特殊设置或错误所导致的
         * 如果 pkt->pts < pkt->dts，则意味着时间戳顺序出现了异常，为了避免可能导致的解码错误或其他问题，选择跳过当前帧，继续处理下一帧数据。
         * 这就是使用 continue 的目的，它会使程序跳过当前循环迭代，直接进入下一次循环迭代。
       */
        else if(pkt->pts < pkt->dts)  //DTS（起床时间） ≤ PTS（出门时间）
        {
            continue;
        }
        framecount++;


        /*下面函数是FFMPEG时间戳转换，如果没有做，视频会播放卡顿 声音画面不同步 花屏和闪退  倍速播放/慢放
         * pkt->pts = av_rescale_q_rnd( pkt->pts, 源时间基, 目标时间基);
         * 把源时间戳 → 精准换算成目标时间戳
        //时间基的转换：参数 1：要换算的值；参数 2：原来的时间基，参数 3：现在的时间基
        //参数 4：换算的规则
        //显示时间基的转化
        源文件（H.264）和目标文件（MP4）时间单位不一样
        必须用 av_rescale_q_rnd 做单位换算
        例如：米 → 厘米 一样
        视频世界的“单位换算器”
       */

        //转换显示时间单位  决定画面什么时候显示  斤---磅  double---1/3 =0.3333
        // 注意：只有“源里本来带时间戳”时才需要换算；h264 裸流已在上面按真实帧率造好
        if(needRescale)
        {
        pkt->pts = av_rescale_q_rnd(pkt->pts,  //  显示时间戳
                                    pformat->streams[video_index]->time_base,  //原来单位
                                    newStream->time_base, //新单位
                                    (AVRounding)(AV_ROUND_INF|AV_ROUND_PASS_MINMAX));//怎么去整
        //转换解码时间单位  决定数据什么时候解码

        pkt->dts=av_rescale_q_rnd(pkt->dts,  //解码时间戳
                                    pformat->streams[video_index]->time_base, //原来单位
                                    newStream->time_base, //新单位
                                    (AVRounding)(AV_ROUND_INF|AV_ROUND_PASS_MINMAX));//怎么取整

        /*
         * av_rescale_q：简单换算 默认取整
         * av_rescale_q_rnd:可以指定怎么取整（更精准）
         * pkt->duration = av_rescale_q(
                pkt->duration,      // 要转换的数值：帧时长
                源时间基,           // 原来的单位
                目标时间基          // 新单位
            );
       */
        //一帧持续显示多长时间，数据的时长，以所属媒体流的时间基准为单位 1s，未知则值为默认值0
        pkt->duration=av_rescale_q(pkt->duration,  //一帧要显示多少个时间单位
                                    pformat->streams[video_index]->time_base,
                                    newStream->time_base);
        }   // end if(needRescale)：源里本来带时间戳时才做单位换算

        qDebug() <<  "pkt->duration" <<  pkt->duration;

        //数据在流媒体中的位置，未知则值为默认值-1
        //这个操作将位置信息设置为 -1。在某些情况下，可能无法确定数据在输入文件中的确切位置（比如从网络流读取数据），因此将位置设置为 -1 表示未知。
        pkt->pos=-1;
        //标识，结合AV_PKT_FLAG使用，其中最低为1表示该数据是一个关键帧
        //这个标志用于指示当前数据包是否为关键帧（I帧
        //说明：这里保持原写法不动。实测 movenc 并不采纳本标志来决定 mp4 的
        //      关键帧表(stss)，改写成“只标 IDR”反而会让 stss 变成 0 条（更糟）。
        pkt->flags|=AV_PKT_FLAG_KEY;
        //packet在stream的index位置
        pkt->stream_index=0;
        //写入数据到输出视频信息结构体汇总

        av_interleaved_write_frame(pformatdest,pkt);// 码流数据进行封装

        //清空
        av_packet_unref(pkt);

        //framecount++;  //帧数 0  1
    }
    //写入尾帧
    av_write_trailer(pformatdest);
    //关闭输出流
    avio_close(pformatdest->pb);
    //释放
    avformat_close_input(&pformat);
    av_free(pformat);
    av_free(pformatdest);

}
/*
 * 时间基 time_base = 尺子的最小刻度（单位）
时间戳 pts/dts/duration = 用这把尺子量出来的刻度数值
H.264 只存画面，不存时间；
时间戳编码时用，文件里不留；
读文件必须重算，视频才正常！
*/
