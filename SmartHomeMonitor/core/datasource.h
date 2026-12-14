#ifndef DATASOURCE_H
#define DATASOURCE_H

// ============================================================
//  DataSource —— 传感器数据与设备控制的**唯一出口**（门面）
//
//  ★ 要解决什么问题：
//     同一份代码在两种机器上跑：
//       板端 i.MX6ULL  → 有 GPIO，自己采集自己判定
//       PC 端 Windows  → 没有 GPIO，界面数据必须从板子来
//     如果 DashboardView / EnvView 直接连 SensorHub（原来的写法），
//     PC 上永远连不到硬件、界面永远是 "--"。
//     与其在 7 个页面里各写一遍 if (有硬件) ... else ...，
//     不如把这件事收成一个门面：视图只连 DataSource，永不关心数据哪来的。
//
//  ★ 模式判定（不需要用户手动选，自动判）：
//     SensorBus::init() 成功 → 本机模式（板子）
//     失败                    → 远程模式（PC），去连 t_setting 里的 sync.host
//     这样同一份 exe 拷到板子和 PC 上都能直接用，不用改配置、不用加参数。
//
//  ★ 控制指令也走这里：
//     环境页 4 个按钮调 DataSource::setPin()，本机模式直接写 GPIO，
//     远程模式发 CTRL 命令给板子。按钮代码两端完全一样。
// ============================================================

#include <QObject>
#include <QString>
#include <QHash>

#include "core/sensorbus.h"

class DataSource : public QObject
{
    Q_OBJECT
public:
    static DataSource* instance();
    static void destroy();

    // 启动数据源（幂等）。在 MainWin 建好之后调用一次即可。
    void start();
    void stop();

    SensorSample lastSample() const;
    bool isRemote() const;
    bool isReady() const;                       // 本机=GPIO 就绪；远程=TCP 已连
    // 用户（小程序/触摸屏）是否手动把蜂鸣器开着。报警短鸣、红外键3 短鸣
    // 前先问一句，别再把人手开的蜂鸣器 300ms 后关掉。
    bool isManualBuzzerOn() const { return m_manualBuzzer; }
    // 输出口当前状态（on = 设备动/亮/响），供小程序上报执行器状态用
    bool outState(int gpio) const { return m_outState.value(gpio, false); }
    QString sourceText() const;                 // "本机采集" / "板端 192.168.14.99:9500"
    QString statusText() const;                 // 给设置页/主控页显示的一句话
    bool isStarted() const { return m_started; }

    // ---- 设备控制（界面统一走这两个）----
    void setPin(int gpio, bool on);
    int  servoToggle();                         // 本机返回实际角度；远程返回 -1（异步，靠回显）
    int  servoAngle() const;                    // 本机=真实角度 0/90；远程=-1（PC 不掌握）

    // 布防开关的唯一入口：红外键7 / 小程序 cmd / 触摸屏开关都走这里，
    // 内部写配置 + 广播 settingChanged，界面才能同步（否则改配置的
    // 和读配置的各干各的，表现为"设置页有时跟得上有时跟不上"）。
    void setArm(bool on);

    // 报警阈值的唯一入口：板端设置页、PC 设置页、小程序 cfg 都走这里。
    // 内部写配置 + 镜像给采集线程（OLED 判定）+ 广播 settingChanged。
    void setThresholds(double smokeV, double flameV, double rainV);

    // 应用**对端下发**的配置（板端收到 PC 的 SET / PC 收到板端的 setting 广播）。
    // ★ 只写配置 + 镜像 + emit settingChanged，**不再回推**，
    //   否则两端互相触发形成回环（PC 推板端 → 板端广播回 PC → PC 又推…）。
    void applyRemoteSetting(const QString& key, const QString& value);

    // ---- 远程配置（设置页保存时调用；本机模式是空操作）----
    void pushSetting(const QString& key, const QString& value);

    // ---- P3 语音（本机=AudioLink 直接录音/放音；远程=RemoteClient 转板端）----
    void startRecord();                          // 开始录音（麦克风在板端）
    void stopRecord();
    void playTts(const QByteArray& pcm, int sampleRate);  // 播一段 TTS 音频

signals:
    void sampleReady(const SensorSample& s);
    void irKeyReceived(quint32 code);           // 只有本机模式会有
    void modeChanged();
    void remoteConnectedChanged(bool connected);
    void audioChunk(const QByteArray& pcm);     // 板端录音流（PC 端 SpeechEngine 消费）
    void audioEnd();                            // 一段录音结束
    void chatUpdate(const QString& type, const QString& text);  // 对话状态/文本（两端 VoiceView 刷新）
    void settingChanged(const QString& key, const QString& value);  // 配置变更广播（设置页同步）

private slots:
    void onLocalSample(const SensorSample& s);

private:
    DataSource();
    DataSource(const DataSource&) = delete;
    DataSource& operator=(const DataSource&) = delete;

    static DataSource* m_instance;

    // 只写配置 + 镜像 + emit（远端下发和本机操作共用，区别只在要不要往外推）
    void applyArm(bool on);
    void applyThresholds(double smokeV, double flameV, double rainV);

    bool m_started = false;
    bool m_remote  = false;
    bool m_manualBuzzer = false;   // 蜂鸣器最后一次是"人手开"还是"人手关"
    QHash<int, bool> m_outState;   // gpio → on（设备语义），上报执行器状态用
    QString m_status;
};

#endif // DATASOURCE_H
