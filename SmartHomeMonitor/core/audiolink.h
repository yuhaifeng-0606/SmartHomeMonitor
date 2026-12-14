#ifndef AUDIOLINK_H
#define AUDIOLINK_H

// ============================================================
//  AudioLink —— 板端音频采集/放音（P3 语音链路的"耳朵和嘴"）
//
//  ★ 为什么独立于 SensorBus：
//     SensorBus 管 GPIO/传感器，AudioLink 管 ALSA 音频，职责不同。
//     语音是 P3 才有的能力，塞进 SensorBus 会让它膨胀。
//
//  ★ 设备怎么定位（★ 绝不写死 card 号）：
//     同一块板子上"声卡"和"摄像头麦"的 card 号会随 USB 枚举顺序变：
//       2026-12-06 声卡=card1 / 摄像头=card0
//       2026-12-09 声卡=card0 / 摄像头=card1
//     所以这里用 arecord/aplay -l 的输出按**名字**匹配：
//       录音 → 名字含 "Camera"（摄像头麦克风，high-speed 带宽稳）
//       放音 → 名字含 "PnP Sound Device"（PCM2902 USB 声卡）
//     名字都没有时回退 hw:0,0 并告警（宁可用错设备，也别静默失败）。
//
//  ★ 为什么用 QProcess 调 arecord/aplay 而不是直接写 ALSA API：
//     arecord/aplay 是成熟工具，自己处理 xrun/重采样/缓冲，代码少且稳；
//     本项目录音是"按住说话"短时触发，放音是"收到 TTS"短时触发，
//     短时子进程的代价可忽略，换来的是可读性和可维护性。
//
//  ★ 声卡 HID 端点解绑：
//     PCM2902 的 HID 接口（音量键）会干扰录音导致 xrun / 进程卡死
//     （SENSOR-BRINGUP Phase 15 实测），启动前按 idVendor=08bb 解绑。
// ============================================================

#include <QObject>
#include <QByteArray>
#include <QString>

class QProcess;

class AudioLink : public QObject
{
    Q_OBJECT
public:
    static AudioLink* instance();
    static void destroy();

    // 探测设备（读 /proc/asound + arecord/aplay -l）。幂等，可重复调用。
    // 返回 true 表示录音与放音设备都可用。
    bool probe();

    bool available() const;            // 录音+放音都可用
    bool recordReady() const;          // 录音可用
    bool playReady() const;            // 放音可用
    QString recordDev() const;         // 例如 "plughw:1,0"
    QString playDev() const;
    QString lastError() const;

    // ---- 录音（按住说话）----
    // 开始录音：起 arecord 子进程，16k/mono/s16le，边录边吐 chunk。
    // 已在录音则返回 false（不重复起）。
    bool startRecord();
    // 停止录音：终止子进程，随后发 recordStopped。
    void stopRecord();
    bool isRecording() const;

    // ---- 放音（TTS 回播）----
    // 播一段 PCM（16bit 有符号 little-endian 单声道）。返回是否成功启动。
    bool playPcm(const QByteArray& pcm, int sampleRate);
    void stopPlay();
    bool isPlaying() const;

signals:
    void recordChunk(const QByteArray& pcm);   // 每 ~20ms 一块
    void recordStopped(const QByteArray& pcm); // 停止时汇总已录字节
    void playFinished();                        // 放音自然结束
    void stateChanged();                        // 设备/状态变化

private:
    AudioLink();
    ~AudioLink() override;
    AudioLink(const AudioLink&) = delete;
    AudioLink& operator=(const AudioLink&) = delete;

    static QString findDevice(bool capture);    // capture=true 找录音卡，false 找放音卡
    static void unbindHidIfNeeded();            // 解绑 PCM2902 的 HID 端点

    static AudioLink* m_instance;

    QProcess* m_rec  = nullptr;
    QProcess* m_play = nullptr;
    QByteArray m_recBuf;                 // 本轮录音已收字节
    QString m_recDev;                    // 空 = 未找到
    QString m_playDev;
    QString m_lastError;
    bool m_probed = false;
};

#endif // AUDIOLINK_H
