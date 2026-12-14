#ifndef SENSORHUB_H
#define SENSORHUB_H

// ============================================================
//  SensorHub —— 传感器采集调度线程
//
//  为什么必须独立线程（单核 528MHz）：
//    DHT11 一次读要拉低 20ms + 收 40bit（约 25ms 全程忙等），
//    ADS1115 四通道各 15ms（共 60ms），超声波一次 60ms。
//    放在 UI 线程里就是肉眼可见的卡顿，必须甩到工作线程。
//
//  节拍（tick = 200ms）：
//    人体红外   每 tick       （最便宜，1us 级）
//    超声波     每 3 tick     （600ms，60ms 开销）
//    ADS1115    每 5 tick     （1s，60ms 开销）
//    DHT11      每 10 tick    （2s，25ms 开销；器件本身要求 >=2s）
//
//  ★ 采集失败不清零上一次的值，只把 validXxx 置 false，
//    界面据此显示"──"而不是闪成 0，避免看起来像传感器跳变。
// ============================================================

#include <QThread>
#include <QMutex>
#include <QElapsedTimer>
#include <thread>

#include "core/sensorbus.h"

class SensorHub : public QThread
{
    Q_OBJECT
public:
    static SensorHub* instance();
    static void destroy();

    void startHub();          // 幂等
    void stopHub();

    void setPaused(bool paused);      // 切页/退出时暂停，省 CPU
    bool isPaused() const;

    SensorSample lastSample() const;  // 线程安全快照

    // ---- 报警阈值镜像（给 OLED 显示用）----
    //  为什么用静态原子量而不是直接 SettingUtil::getDouble()：
    //    SettingUtil 的缓存是个 QMap，由 GUI 线程写（设置页保存时），
    //    采集线程同时读 Qt 容器不是线程安全的。这里只存 3 个整数（单位 mV），
    //    用原子量传值，既不会竞态，也不用每 2s 去锁一次。
    static void   setThresholds(double smokeV, double flameV, double rainV);
    static double thresholdSmoke();
    static double thresholdFlame();
    static double thresholdRain();

signals:
    void sampleReady(const SensorSample& sample);
    void irKeyReceived(quint32 code);   // 红外 NEC 原码（address+~address+cmd+~cmd）

protected:
    void run() override;

private:
    SensorHub();
    SensorHub(const SensorHub&) = delete;
    SensorHub& operator=(const SensorHub&) = delete;

    // OLED 状态页（每 2s 刷一次，和 DHT11 同节拍）
    void refreshOled(const SensorSample& s);

    static SensorHub* m_instance;

    mutable QMutex m_mutex;      // 保护 m_sample
    SensorSample   m_sample;
    bool           m_paused = false;
    volatile bool  m_stop   = false;
    bool           m_started = false;
    std::thread    m_irThread;   // 红外监听线程（Qt 5.9 无 QThread::create，用 std::thread）
};

#endif // SENSORHUB_H
