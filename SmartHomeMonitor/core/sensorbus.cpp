#include "core/sensorbus.h"
#include "core/logutil.h"

#include <QElapsedTimer>
#include <QDebug>
#include <cstdio>

#if defined(Q_OS_UNIX)
#  include <fcntl.h>
#  include <unistd.h>
#  include <stdint.h>
#  include <time.h>
#  include <pthread.h>
#  include <sched.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#endif

namespace {

// ---- i.MX6ULL GPIO 寄存器基址（每 bank 4KB）----
const quint32 kGpio1Base = 0x0209C000;
const quint32 kGpio4Base = 0x020A8000;
const quint32 kGpio5Base = 0x020AC000;

const int kOffDR   = 0x00;   // 数据寄存器
const int kOffGDIR = 0x04;   // 方向寄存器 1=输出
const int kOffPSR  = 0x08;   // 引脚状态寄存器

// ---- 引脚号（唯一来源在 sensorbus.h 的 SensorBus::Pin 枚举，这里只是别名）----
const int kPinScl    = SensorBus::PinScl;
const int kPinSda    = SensorBus::PinSda;
const int kPinDht    = SensorBus::PinDht;
const int kPinPir    = SensorBus::PinPir;
const int kPinTrig   = SensorBus::PinTrig;
const int kPinEcho   = SensorBus::PinEcho;
const int kPinIr     = SensorBus::PinIr;
const int kPinBuzzer = SensorBus::PinBuzzer;  // 低电平响
const int kPinLed    = SensorBus::PinLed;     // 高电平亮
const int kPinFan    = SensorBus::PinFan;     // 继电器 T1，高电平吸合=转
const int kPinRelay1 = SensorBus::PinRelay1;
const int kPinRelay2 = SensorBus::PinRelay2;
const int kPinServo  = SensorBus::PinServo;
const int kPinTmDio  = SensorBus::PinTmDio;
const int kPinTmClk  = SensorBus::PinTmClk;

// ---- ADS1115 ----
const quint8 kAdsAddr = 0x48;
const double kAdsLsb  = 0.000125;   // PGA ±4.096V → 4.096/32768

// 启动时要清掉 sysfs 占用，避免内核与 mmap 抢 GDIR
const int kAllPins[] = {
    kPinScl, kPinSda, kPinDht, kPinPir, kPinTrig, kPinEcho, kPinIr,
    kPinBuzzer, kPinLed, kPinFan, kPinRelay1, kPinRelay2,
    kPinServo, kPinTmDio, kPinTmClk
};

} // namespace

SensorBus* SensorBus::m_instance = nullptr;

SensorBus* SensorBus::instance()
{
    if (!m_instance)
        m_instance = new SensorBus();
    return m_instance;
}

void SensorBus::destroy()
{
    delete m_instance;
    m_instance = nullptr;
}

SensorBus::SensorBus() = default;

bool SensorBus::hardwareAvailable()
{
#if defined(Q_OS_UNIX)
    return true;
#else
    return false;
#endif
}

bool SensorBus::init()
{
    if (m_ready)
        return true;

#if !defined(Q_OS_UNIX)
    m_lastError = QStringLiteral("本机非 Linux，硬件访问未启用");
    return false;
#else
    // 1. 清掉可能存在的 sysfs export（体检脚本跑过会留下），
    //    否则内核和我们的 mmap 会同时改 GDIR
    for (size_t i = 0; i < sizeof(kAllPins) / sizeof(kAllPins[0]); ++i) {
        int fd = ::open("/sys/class/gpio/unexport", O_WRONLY);
        if (fd >= 0) {
            const QByteArray s = QByteArray::number(kAllPins[i]);
            if (::write(fd, s.constData(), s.size()) < 0) { /* 本来就没 export，忽略 */ }
            ::close(fd);
        }
    }

    // 2. mmap 三个 bank
    m_memFd = ::open("/dev/mem", O_RDWR | O_SYNC);
    if (m_memFd < 0) {
        m_lastError = QStringLiteral("打开 /dev/mem 失败（需要 root）");
        LogUtil::error("传感器", m_lastError);
        return false;
    }

    void* p1 = ::mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, m_memFd, kGpio1Base);
    void* p4 = ::mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, m_memFd, kGpio4Base);
    void* p5 = ::mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, m_memFd, kGpio5Base);
    if (p1 == MAP_FAILED || p4 == MAP_FAILED || p5 == MAP_FAILED) {
        m_lastError = QStringLiteral("mmap GPIO 寄存器失败");
        LogUtil::error("传感器", m_lastError);
        if (p1 != MAP_FAILED) ::munmap(p1, 0x1000);
        if (p4 != MAP_FAILED) ::munmap(p4, 0x1000);
        if (p5 != MAP_FAILED) ::munmap(p5, 0x1000);
        ::close(m_memFd);
        m_memFd = -1;
        return false;
    }
    m_gpio1 = static_cast<volatile quint32*>(p1);
    m_gpio4 = static_cast<volatile quint32*>(p4);
    m_gpio5 = static_cast<volatile quint32*>(p5);

    m_ready = true;

    // 3. 输入脚设输入；输出脚设输出并给安全电平
    pinDir(kPinDht,  false);
    pinDir(kPinPir,  false);
    pinDir(kPinEcho, false);
    applySafeState();

    // 4. 总线空闲：SCL/SDA 释放为高
    sda(1);
    scl(1);
    delayUs(20);

    LogUtil::info("传感器", QStringLiteral("SensorBus 就绪（GPIO1/4/5 已 mmap）"));
    return true;
#endif
}

void SensorBus::applySafeState()
{
#if defined(Q_OS_UNIX)
    if (!m_ready)
        return;

    // 输出类全部先拉低，只有蜂鸣器是低电平触发 → 写高=静音
    pinDir(kPinLed,    true);  pinWrite(kPinLed,    false);
    pinDir(kPinFan,    true);  pinWrite(kPinFan,    false);   // 继电器断开=风扇停
    pinDir(kPinRelay1, true);  pinWrite(kPinRelay1, false);
    pinDir(kPinRelay2, true);  pinWrite(kPinRelay2, false);
    pinDir(kPinServo,  true);  pinWrite(kPinServo,  false);
    pinDir(kPinBuzzer, true);  pinWrite(kPinBuzzer, true);   // ★ 静音
    pinDir(kPinTmDio,  true);  pinWrite(kPinTmDio,  false);
    pinDir(kPinTmClk,  true);  pinWrite(kPinTmClk,  false);

    // Trig 拉低待命
    pinDir(kPinTrig,   true);  pinWrite(kPinTrig,   false);

    // 诊断：回读三个 bank 的实际寄存器值，确认写入真的到达硬件
    // （GPIO5 曾出现"写了但读回是旧值"的情况，靠这行定位）
    if (m_gpio1 && m_gpio4 && m_gpio5) {
        std::fprintf(stderr,
                     "[SafeState] G1 DR=%08X GDIR=%08X | G4 DR=%08X GDIR=%08X | G5 DR=%08X GDIR=%08X\n",
                     m_gpio1[0], m_gpio1[1], m_gpio4[0], m_gpio4[1], m_gpio5[0], m_gpio5[1]);
        std::fflush(stderr);
    }
#endif
}

// ------------------------------------------------------------------
//  寄存器原语
// ------------------------------------------------------------------
volatile quint32* SensorBus::bankOf(int gpio) const
{
    if (gpio < 0 || gpio >= 160)
        return nullptr;
    const int bank = gpio / 32;          // 0=GPIO1, 3=GPIO4, 4=GPIO5
    if (bank == 0) return m_gpio1;
    if (bank == 3) return m_gpio4;
    if (bank == 4) return m_gpio5;
    return nullptr;
}

void SensorBus::pinDir(int gpio, bool out)
{
#if defined(Q_OS_UNIX)
    volatile quint32* g = bankOf(gpio);
    if (!g) return;
    const int bit = gpio % 32;
    quint32 x = g[kOffGDIR / 4];
    if (out) x |=  (1u << bit);
    else     x &= ~(1u << bit);
    g[kOffGDIR / 4] = x;
#else
    Q_UNUSED(gpio) Q_UNUSED(out)
#endif
}

void SensorBus::pinWrite(int gpio, bool high)
{
#if defined(Q_OS_UNIX)
    volatile quint32* g = bankOf(gpio);
    if (!g) return;
    const int bit = gpio % 32;
    quint32 x = g[kOffDR / 4];
    if (high) x |=  (1u << bit);
    else      x &= ~(1u << bit);
    g[kOffDR / 4] = x;
#else
    Q_UNUSED(gpio) Q_UNUSED(high)
#endif
}

int SensorBus::pinRead(int gpio)
{
#if defined(Q_OS_UNIX)
    volatile quint32* g = bankOf(gpio);
    if (!g) return -1;
    return static_cast<int>((g[kOffPSR / 4] >> (gpio % 32)) & 1u);
#else
    Q_UNUSED(gpio)
    return -1;
#endif
}

void SensorBus::setPin(int gpio, bool high)
{
    pinDir(gpio, true);
    pinWrite(gpio, high);
}

int SensorBus::readPin(int gpio)
{
    return pinRead(gpio);
}

// 舵机软件 PWM：50Hz（20ms 周期），高电平 0.5~2.5ms 对应 0~180°。
// 关键点：原来固定发 90°，连点第二次时舵机已经在 90° → 看起来"没反应"。
// 改成 0° ↔ 90° 往返，每次点击都有可见动作；角度记在 m_servoAngle 里。
int SensorBus::servoToggle()
{
#if defined(Q_OS_UNIX)
    if (!m_ready && !init())
        return -1;
    const int target = (m_servoAngle == 0) ? 90 : 0;

    const int kPeriodUs = 20000;                  // 50Hz
    const int kPulses   = 10;                     // 10 × 20ms = 200ms，够转到位且不卡界面
    const int kHiUs     = 500 + target * 2000 / 180;   // 0°=0.5ms / 90°=1.5ms

    pinDir(kPinServo, true);
    for (int p = 0; p < kPulses; ++p) {
        pinWrite(kPinServo, true);
        delayUs(kHiUs);
        pinWrite(kPinServo, false);
        delayUs(kPeriodUs - kHiUs);
    }
    pinWrite(kPinServo, false);
    m_servoAngle = target;
    return target;
#else
    return -1;
#endif
}

void SensorBus::delayUs(int us)
{
#if defined(Q_OS_UNIX)
    struct timespec a, b;
    ::clock_gettime(CLOCK_MONOTONIC, &a);
    do { ::clock_gettime(CLOCK_MONOTONIC, &b); }
    while ((b.tv_sec - a.tv_sec) * 1000000LL + (b.tv_nsec - a.tv_nsec) / 1000 < us);
#else
    Q_UNUSED(us)
#endif
}

double SensorBus::nowUs() const
{
#if defined(Q_OS_UNIX)
    struct timespec t;
    ::clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
#else
    return 0.0;
#endif
}

// ------------------------------------------------------------------
//  软件 I2C（bit-bang，5us 级时序）
// ------------------------------------------------------------------
void SensorBus::scl(int v) { pinDir(kPinScl, true); pinWrite(kPinScl, v != 0); }
void SensorBus::sda(int v) { pinDir(kPinSda, true); pinWrite(kPinSda, v != 0); }
void SensorBus::sdaInput() { pinDir(kPinSda, false); }

void SensorBus::i2cStart()
{
    sda(1); scl(1); delayUs(5);
    sda(0); delayUs(5);
    scl(0); delayUs(5);
}

void SensorBus::i2cStop()
{
    sda(0); scl(1); delayUs(5);
    sda(1); delayUs(5);
}

int SensorBus::i2cWrite(quint8 b)
{
    for (int i = 0; i < 8; ++i) {
        sda((b & 0x80) ? 1 : 0);
        b = static_cast<quint8>(b << 1);
        delayUs(2);
        scl(1); delayUs(5);
        scl(0); delayUs(2);
    }
    sdaInput(); delayUs(2);
    scl(1); delayUs(5);
    const int nack = pinRead(kPinSda);
    scl(0); delayUs(2);
    return nack;
}

quint8 SensorBus::i2cRead(bool ack)
{
    quint8 b = 0;
    sdaInput();
    for (int i = 0; i < 8; ++i) {
        delayUs(2);
        scl(1); delayUs(5);
        b = static_cast<quint8>((b << 1) | pinRead(kPinSda));
        scl(0); delayUs(2);
    }
    sda(ack ? 0 : 1); delayUs(2);
    scl(1); delayUs(5);
    scl(0); delayUs(2);
    sdaInput();
    return b;
}

int SensorBus::adsWrite(quint8 reg, quint16 v)
{
    i2cStart();
    if (i2cWrite(kAdsAddr << 1)) { i2cStop(); return -1; }
    if (i2cWrite(reg))           { i2cStop(); return -1; }
    if (i2cWrite(static_cast<quint8>(v >> 8))) { i2cStop(); return -1; }
    if (i2cWrite(static_cast<quint8>(v & 0xFF))) { i2cStop(); return -1; }
    i2cStop();
    return 0;
}

int SensorBus::adsRead(quint8 reg, quint16* out)
{
    i2cStart();
    if (i2cWrite(kAdsAddr << 1))            { i2cStop(); return -1; }
    if (i2cWrite(reg))                      { i2cStop(); return -1; }
    i2cStart();
    if (i2cWrite(static_cast<quint8>((kAdsAddr << 1) | 1))) { i2cStop(); return -1; }
    const quint8 hi = i2cRead(true);
    const quint8 lo = i2cRead(false);
    i2cStop();
    *out = static_cast<quint16>((hi << 8) | lo);
    return 0;
}

// ch 0..3：MUX = 100/101/110/111 = AINx 对 GND 单端
//   000~011 是差分，用错会读到通道间电位差（可能为负）
int SensorBus::adsReadChannel(int ch, quint16* raw)
{
    const quint16 cfg = static_cast<quint16>(
        0x8000 | (static_cast<quint16>(ch + 4) << 12) | (1 << 9) | (1 << 8) | (4 << 5) | 3);
    if (adsWrite(0x01, cfg) != 0)
        return -1;
    delayUs(15000);            // 128SPS 单次转换约 7.8ms，留余量
    return adsRead(0x00, raw);
}

bool SensorBus::readAds4(double v[4])
{
    if (!m_ready && !init())
        return false;
#if !defined(Q_OS_UNIX)
    return false;
#else
    for (int c = 0; c < 4; ++c) {
        quint16 raw = 0;
        if (adsReadChannel(c, &raw) != 0) {
            // 读失败时重试一次（总线偶发被抢占）
            if (adsReadChannel(c, &raw) != 0)
                return false;
        }
        v[c] = static_cast<qint16>(raw) * kAdsLsb;
    }
    return true;
#endif
}

// ------------------------------------------------------------------
//  DHT11（单总线）
// ------------------------------------------------------------------
int SensorBus::waitLevel(int pin, int level, double timeoutUs)
{
    const double t0 = nowUs();
    while (pinRead(pin) != level) {
        if (nowUs() - t0 > timeoutUs)
            return -1;
    }
    return 0;
}

bool SensorBus::dht11Read(quint8 d[5])
{
#if !defined(Q_OS_UNIX)
    return false;
#else
    for (int i = 0; i < 5; ++i)
        d[i] = 0;

    // ★ 为什么必须临时提实时优先级：
    //   DHT11 用高电平宽度区分 bit —— 26~28us 判 0、70us 判 1。
    //   单核 528MHz 上 Qt 主线程随时可能插进来跑几十 us，边沿间隔就被拉长，
    //   0 被判成 1、校验和必错。挪到命令行单独跑 rsync 一样能过，但在应用里过不了。
    //   安全边界：每个 waitLevel 最多等 300us，40 位整轮约 12ms，
    //   优先级只取 10（低于内核中断线程），且读完立刻恢复 SCHED_OTHER。
    pthread_t self = pthread_self();
    int oldPolicy = SCHED_OTHER;
    struct sched_param oldParam;
    oldParam.sched_priority = 0;
    pthread_getschedparam(self, &oldPolicy, &oldParam);

    struct sched_param rt;
    rt.sched_priority = 10;
    const bool rtOk = (pthread_setschedparam(self, SCHED_FIFO, &rt) == 0);

    bool ret = false;
    do {
        // 起始：主机拉低 20ms 后释放
        pinDir(kPinDht, true);
        pinWrite(kPinDht, false);
        ::usleep(20000);
        pinWrite(kPinDht, true);
        pinDir(kPinDht, false);          // 释放为输入

        if (waitLevel(kPinDht, 0, 300) < 0) break;   // 响应低
        if (waitLevel(kPinDht, 1, 300) < 0) break;
        if (waitLevel(kPinDht, 0, 300) < 0) break;

        bool ok = true;
        for (int i = 0; i < 40; ++i) {
            if (waitLevel(kPinDht, 1, 300) < 0) { ok = false; break; }
            const double t0 = nowUs();
            if (waitLevel(kPinDht, 0, 300) < 0) { ok = false; break; }
            if (nowUs() - t0 > 50)           // 26~28us=0，70us=1
                d[i / 8] |= static_cast<quint8>(1 << (7 - (i % 8)));
        }
        if (!ok)
            break;

        const quint8 sum = static_cast<quint8>(d[0] + d[1] + d[2] + d[3]);
        ret = (sum == d[4]);
    } while (false);

    if (rtOk)
        pthread_setschedparam(self, oldPolicy, &oldParam);

    return ret;
#endif
}

bool SensorBus::readDht11(int* tempC, int* humidity)
{
    if (!m_ready && !init())
        return false;

    // ★ 单核 528MHz 的坑：DHT11 靠 busy-wait 判边沿宽度（26~28us vs 70us），
    //   Qt 主线程随时可能抢占，一次抢占就把时序撕碎 → 握手超时。
    //   失败是"没建立通信"，器件没被有效触发，立即重试不违反 2s 采样间隔约束。
    //   实测：不放重试时成功率约 1/3，放 3 次后基本都能出数。
    for (int attempt = 0; attempt < 3; ++attempt) {
        quint8 d[5];
        if (dht11Read(d)) {
            if (humidity) *humidity = d[0];
            if (tempC)    *tempC    = d[2];
            return true;
        }
        delayUs(3000);
    }
    return false;
}

// ------------------------------------------------------------------
//  HC-SR04 超声波
// ------------------------------------------------------------------
bool SensorBus::readDistance(double* cm)
{
    if (!m_ready && !init())
        return false;
#if !defined(Q_OS_UNIX)
    return false;
#else
    // 1. 等 Echo 回到低（上一轮残留）
    double t0 = nowUs();
    while (pinRead(kPinEcho) == 1) {
        if (nowUs() - t0 > 60000)
            return false;
    }

    // 2. Trig 给 >=10us 高脉冲（直接写寄存器，比 sysfs 稳）
    pinDir(kPinTrig, true);
    pinWrite(kPinTrig, true);
    const double t = nowUs();
    while (nowUs() - t < 15) { }
    pinWrite(kPinTrig, false);

    // 3. 等上升沿
    t0 = nowUs();
    bool got = false;
    while (nowUs() - t0 < 50000) {
        if (pinRead(kPinEcho) == 1) { got = true; break; }
    }
    if (!got)
        return false;

    // 4. 量高电平宽度
    const double rise = nowUs();
    while (pinRead(kPinEcho) == 1) {
        if (nowUs() - rise > 30000) {   // 卡死保护：Echo 恒高通常是线悬空
            return false;
        }
    }
    const double pulse = nowUs() - rise;
    const double d = pulse * 0.0172;    // 340m/s 往返 / 2
    if (d <= 2.0 || d >= 400.0)
        return false;                   // 太近/太远都不算有效
    if (cm) *cm = d;
    return true;
#endif
}

// ------------------------------------------------------------------
//  人体红外（HC-SR501 输出，高=有人）
// ------------------------------------------------------------------
int SensorBus::readPir()
{
    if (!m_ready && !init())
        return -1;
    return pinRead(kPinPir);
}

// ------------------------------------------------------------------
//  红外 NEC 解码（HX1838 OUT = gpio22，空闲高电平，低电平=载波脉冲）
//
//  一帧：9ms 引导低 + 4.5ms 高 + 32bit（LSB first）
//        bit0 = 560us 高、bit1 = 1690us 高（低脉冲都是 560us）
//  返回 32bit 原码（address + ~address + command + ~command）。
//  阻塞至多约 120ms，读不到返回 false。同 DHT11 一样临时提实时优先级，
//  避免单核抢占把 560us/1690us 的边沿宽度撕碎。
// ------------------------------------------------------------------
bool SensorBus::readIrNec(quint32* code)
{
#if !defined(Q_OS_UNIX)
    Q_UNUSED(code)
    return false;
#else
    if (!m_ready && !init())
        return false;
    if (!code)
        return false;

    pinDir(kPinIr, false);

    // ★ 诊断开关：SHM_IR_DEBUG=1 时打印每帧的实测脉宽与失败原因
    const bool dbg = qEnvironmentVariableIsSet("SHM_IR_DEBUG");
    const int kMaxEdge = 200;

    pthread_t self = pthread_self();
    int oldPolicy = SCHED_OTHER;
    struct sched_param oldParam;
    oldParam.sched_priority = 0;
    pthread_getschedparam(self, &oldPolicy, &oldParam);
    struct sched_param rt;
    rt.sched_priority = 10;
    const bool rtOk = (pthread_setschedparam(self, SCHED_FIFO, &rt) == 0);

    // ---- 1. 等起始下降沿：慢轮询（300us 一次），空闲时不烧 CPU ----
    bool gotStart = false;
    {
        const double tw = nowUs();
        while (pinRead(kPinIr) != 0) {
            if (nowUs() - tw > 120000.0)
                break;
            ::usleep(300);
        }
        gotStart = (pinRead(kPinIr) == 0);
    }

    // ---- 2. 紧循环把整帧的每个边沿时刻记下来 ----
    //   ★ 不再"逐位 waitLevel"：那种测法是被动等下一条边沿，中途被内核
    //     抢占一次，这次测量就废了且无法补救；实测表现为整帧位宽一起
    //     多出 ~300us，解出 0x28/0x4A 这类与正码差一位的错码。
    //     整帧记时间戳后离线解码，所有位宽共用同一时基。
    double et[kMaxEdge];
    int nEdge = 0;
    int level = 1;
    if (gotStart) {
        level = 0;
        et[nEdge++] = nowUs();          // 引导低电平起点
        const double t0 = et[0];
        while (nowUs() - t0 < 150000.0) {
            const double t = nowUs();
            const int cur = pinRead(kPinIr);
            if (cur != level) {
                level = cur;
                et[nEdge++] = t;
                if (nEdge >= kMaxEdge)
                    break;
            } else if (nEdge > 40 && level == 1 && (t - et[nEdge - 1]) > 3000.0) {
                break;                  // 一帧结束后线会一直保持高
            }
        }
    }

    // ---- 3. 清洗：丢掉 <200us 的毛刺并把同电平相邻段合并 ----
    //   ★ 实测这一路信号在长导线下会串毛刺，一个 560us 高电平被拆成
    //     144 + 552 两段，位宽判定必然出错。短段直接丢弃、相邻同电平
    //     合并，能把被拆开的脉冲还原。
    struct Seg { int lv; double dur; };
    Seg sg[220];
    int ns = 0;
    for (int i = 0; i + 1 < nEdge; ++i) {
        const double d = et[i + 1] - et[i];
        const int lv = (i % 2 == 0) ? 0 : 1;      // et[0] 是下降沿后的低电平
        if (d < 200.0)
            continue;                             // 毛刺，丢弃
        if (ns > 0 && sg[ns - 1].lv == lv) {
            sg[ns - 1].dur += d;                  // 同电平相邻段合并
            continue;
        }
        if (ns < 220) {
            sg[ns].lv = lv;
            sg[ns].dur = d;
            ns++;
        }
    }

    // ---- 4. 解码：找 9ms 引导低 → 4.5ms 引导高 → 32 位 ----
    double wLow = 0.0, wHigh = 0.0, wmin = 0.0, wmax = 0.0, thr = 0.0;
    double wBit[32] = {0};
    quint32 val = 0;
    int bits = 0, ambiguous = 0;
    QString fail;
    bool ret = false;

    do {
        if (!gotStart) {
            fail = QStringLiteral("120ms 内无下降沿（无信号）");
            break;
        }
        if (ns < 8) {
            fail = QStringLiteral("有效段太少（%1）").arg(ns);
            break;
        }
        int gi = -1;
        for (int i = 0; i + 2 < ns; ++i) {
            if (sg[i].lv == 0 && sg[i].dur >= 6000.0 && sg[i].dur <= 11000.0) {
                gi = i;
                break;
            }
        }
        if (gi < 0) {
            fail = QStringLiteral("无 9ms 引导低（%1 段）").arg(ns);
            break;
        }
        wLow  = sg[gi].dur;
        wHigh = sg[gi + 1].dur;
        if (sg[gi + 1].lv != 1 || wHigh < 3000.0 || wHigh > 6000.0) {
            fail = QStringLiteral("引导高 %1us 非数据帧（重复码）").arg(wHigh, 0, 'f', 0);
            break;
        }
        if (ns < gi + 66) {                        // 32 位共需 66 段
            fail = QStringLiteral("数据位不全（%1 段）").arg(ns);
            break;
        }

        for (int b = 0; b < 32; ++b) {
            wBit[b] = sg[gi + 3 + 2 * b].dur;      // 第 b 位的高电平
            bits++;
        }

        wmin = wmax = wBit[0];
        for (int i = 1; i < 32; ++i) {
            if (wBit[i] < wmin) wmin = wBit[i];
            if (wBit[i] > wmax) wmax = wBit[i];
        }
        if (wmin < 200.0 || wmax > 3000.0) {
            fail = QStringLiteral("位宽异常 min=%1 max=%2").arg(wmin, 0, 'f', 0)
                       .arg(wmax, 0, 'f', 0);
            break;
        }
        thr = (wmin + wmax) * 0.5;

        // ★ 互补位互证：NEC 里 cmd 的第 i 位与 ~cmd 的同一位必然相反。
        //   对比 "原点对"（addr/`~addr`、cmd/`~cmd`），谁更长谁就是 1。
        //   同一信息在一帧里有正反两份，比单看一个阈值抗抖动得多。
        auto decideBit = [&](int iPos, int iNeg) -> int {
            const double d = wBit[iPos] - wBit[iNeg];
            if (d > 250.0)
                return 1;
            if (d < -250.0)
                return 0;
            ++ambiguous;
            return (wBit[iPos] > thr) ? 1 : 0;
        };

        quint8 addr = 0, cmd = 0;
        for (int i = 0; i < 8; ++i) {
            if (decideBit(i, 8 + i))
                addr = static_cast<quint8>(addr | (1u << i));
            if (decideBit(16 + i, 24 + i))
                cmd = static_cast<quint8>(cmd | (1u << i));
        }
        if (ambiguous > 6) {                       // 太多位不可信，宁可不报
            fail = QStringLiteral("互补位也不一致（%1 位）").arg(ambiguous);
            break;
        }

        val = static_cast<quint32>(addr)
            | (static_cast<quint32>(static_cast<quint8>(~addr)) << 8)
            | (static_cast<quint32>(cmd) << 16)
            | (static_cast<quint32>(static_cast<quint8>(~cmd)) << 24);
        *code = val;
        ret = true;
    } while (false);

    if (dbg && (ret || nEdge > 0)) {
        qInfo().nospace() << "[IR] " << (ret ? "OK  " : "FAIL")
                          << " guideLow=" << static_cast<int>(wLow)
                          << "us guideHigh=" << static_cast<int>(wHigh)
                          << "us edges=" << nEdge << " segs=" << ns
                          << " bits=" << bits << " amb=" << ambiguous
                          << " code=0x" << QString::number(val, 16).rightJustified(8, '0')
                          << "  " << fail;
        if (bits > 0) {
            QString ws;
            for (int i = 0; i < bits; ++i)
                ws += QString::number(static_cast<int>(wBit[i])) + QLatin1Char(' ');
            qInfo().nospace() << "[IR]    位宽: " << ws;
        }
    }

    if (rtOk)
        pthread_setschedparam(self, oldPolicy, &oldParam);
    return ret;
#endif
}

// ------------------------------------------------------------------
//  TM1637 四位数码管（CLK=gpio133 / DIO=gpio132，软件 bit-bang）
//
//  ★ 数码管本身没有显存保持，不上电主动送段码就永远是黑的。
//    所以显示必须由程序周期性刷新（SensorHub 每轮 DHT11 成功后刷一次）。
//
//  协议（类 I2C）：START=CLK 高时 DIO 下降；LSB first；CLK 高时采样；
//  第 8 个时钟后拉低 DIO 为 ACK；STOP=CLK 高时 DIO 上升。
//  命令：0x40 写显存自动地址 / 0xC0 起始地址 / 0x88|亮度 开显示。
// ------------------------------------------------------------------
namespace {
// 共阴段码 0~9，索引 10 = '-'，索引 11 = 空白
const quint8 kSeg[12] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
    0x40,   // '-'
    0x00    // 空白
};
}

void SensorBus::tmClk(int v) { pinDir(kPinTmClk, true); pinWrite(kPinTmClk, v != 0); }
void SensorBus::tmDio(int v) { pinDir(kPinTmDio, true); pinWrite(kPinTmDio, v != 0); }
void SensorBus::tmDioInput() { pinDir(kPinTmDio, false); }

void SensorBus::tmStart()
{
    tmClk(1); tmDio(1); delayUs(2);
    tmDio(0); delayUs(2);
}

void SensorBus::tmStop()
{
    tmClk(0); delayUs(2);
    tmDio(0); delayUs(2);
    tmClk(1); delayUs(2);
    tmDio(1); delayUs(2);
}

int SensorBus::tmWrite(quint8 b)
{
    for (int i = 0; i < 8; ++i) {
        tmClk(0); delayUs(1);
        tmDio(b & 1); delayUs(1);
        tmClk(1); delayUs(3);
        b >>= 1;
    }
    // ACK 时隙：释放 DIO 让模块拉低
    tmClk(0); delayUs(1);
    tmDioInput(); delayUs(2);
    tmClk(1); delayUs(3);
    const int ack = pinRead(kPinTmDio);
    tmClk(0); delayUs(1);
    return ack;
}

void SensorBus::tm1637ShowDigits(const quint8 seg[4], int bright)
{
    if (!m_ready && !init())
        return;

    // 1. 写显存，地址自动递增
    tmStart(); tmWrite(0x40); tmStop();
    // 2. 从第 1 位开始送 4 字节段码
    tmStart(); tmWrite(0xC0);
    for (int i = 0; i < 4; ++i)
        tmWrite(seg[i]);
    tmStop();
    // 3. 开显示 + 亮度（0~7）
    tmStart(); tmWrite(static_cast<quint8>(0x88 | (bright & 0x07))); tmStop();
}

void SensorBus::tm1637ShowTh(int tempC, int hum)
{
    quint8 seg[4];

    if (tempC < 0 || tempC > 99 || hum < 0 || hum > 99) {
        // 读不到：显示 "----"
        for (int i = 0; i < 4; ++i)
            seg[i] = kSeg[10];
        tm1637ShowDigits(seg);
        return;
    }

    // 前两位温度、后两位湿度，中间用第 2 位的小数点当分隔 → "26.73"
    seg[0] = kSeg[(tempC / 10) % 10];
    seg[1] = static_cast<quint8>(kSeg[tempC % 10] | 0x80);
    seg[2] = kSeg[(hum / 10) % 10];
    seg[3] = kSeg[hum % 10];
    tm1637ShowDigits(seg);
}

// ============================================================
//  SSD1306 0.96" OLED（128x64，软件 I2C，与 ADS1115 同总线，地址 0x3C）
//
//  为什么现在才做进来：
//    tools/ssd1306_test.c 早就验证过"硬件 + 接线 + 初始化序列"是对的，
//    但那是个独立程序。主程序里从来没调用过 oledInit()，屏连 0xAF
//    （显示开）都没收到过，所以一直全黑 —— 不是坏了，是没人点亮它。
//
//  为什么小写字母按大写显示：
//    屏只有 64 像素高、一页 8 像素。小写字母的 x-height 只占 5 像素，
//    挤在 7 像素的格子里上下都要留白，实际看起来会"缺一截"；
//    而状态页要的是"一眼看清 IP 和数字"，全大写更清楚，也省 26 个字模。
// ============================================================

namespace {

const quint8 kOledAddr = 0x3C;

// 5x7 点阵，每字符 5 列，bit0 = 最上面一像素（与 SSD1306 页内 bit0 朝上一致）
struct OledGlyph { char c; quint8 col[5]; };

const OledGlyph kOledFont[] = {
    { ' ', {0x00,0x00,0x00,0x00,0x00} },
    { '-', {0x08,0x08,0x08,0x08,0x08} },
    { '.', {0x00,0x60,0x60,0x00,0x00} },
    { ',', {0x00,0x50,0x30,0x00,0x00} },
    { ':', {0x00,0x36,0x36,0x00,0x00} },
    { ';', {0x00,0x56,0x36,0x00,0x00} },
    { '/', {0x20,0x10,0x08,0x04,0x02} },
    { '\\',{0x02,0x04,0x08,0x10,0x20} },
    { '%', {0x62,0x64,0x08,0x13,0x23} },
    { '?', {0x02,0x01,0x51,0x09,0x06} },
    { '!', {0x00,0x00,0x5F,0x00,0x00} },
    { '+', {0x08,0x08,0x3E,0x08,0x08} },
    { '=', {0x14,0x14,0x14,0x14,0x14} },
    { '*', {0x14,0x08,0x3E,0x08,0x14} },
    { '(', {0x00,0x1C,0x22,0x41,0x00} },
    { ')', {0x00,0x41,0x22,0x1C,0x00} },
    { '[', {0x00,0x7F,0x41,0x41,0x00} },
    { ']', {0x00,0x41,0x41,0x7F,0x00} },
    { '#', {0x14,0x7F,0x14,0x7F,0x14} },
    { '_', {0x40,0x40,0x40,0x40,0x40} },
    { '|', {0x00,0x00,0x7F,0x00,0x00} },
    { '<', {0x08,0x14,0x22,0x41,0x00} },
    { '>', {0x00,0x41,0x22,0x14,0x08} },
    { '@', {0x3E,0x41,0x5D,0x59,0x4E} },
    { '\'',{0x00,0x05,0x03,0x00,0x00} },
    { '"', {0x00,0x07,0x00,0x07,0x00} },
    { '&', {0x36,0x49,0x55,0x22,0x50} },
    { '$', {0x24,0x2A,0x7F,0x2A,0x12} },
    { '^', {0x04,0x02,0x01,0x02,0x04} },
    { '~', {0x08,0x04,0x08,0x10,0x08} },

    { '0', {0x3E,0x51,0x49,0x45,0x3E} },
    { '1', {0x00,0x42,0x7F,0x40,0x00} },
    { '2', {0x42,0x61,0x51,0x49,0x46} },
    { '3', {0x21,0x41,0x45,0x4B,0x31} },
    { '4', {0x18,0x14,0x12,0x7F,0x10} },
    { '5', {0x27,0x45,0x45,0x45,0x39} },
    { '6', {0x3C,0x4A,0x49,0x49,0x30} },
    { '7', {0x01,0x71,0x09,0x05,0x03} },
    { '8', {0x36,0x49,0x49,0x49,0x36} },
    { '9', {0x06,0x49,0x49,0x29,0x1E} },

    { 'A', {0x7E,0x11,0x11,0x11,0x7E} },
    { 'B', {0x7F,0x49,0x49,0x49,0x36} },
    { 'C', {0x3E,0x41,0x41,0x41,0x22} },
    { 'D', {0x7F,0x41,0x41,0x22,0x1C} },
    { 'E', {0x7F,0x49,0x49,0x49,0x41} },
    { 'F', {0x7F,0x09,0x09,0x09,0x01} },
    { 'G', {0x3E,0x41,0x49,0x49,0x7A} },
    { 'H', {0x7F,0x08,0x08,0x08,0x7F} },
    { 'I', {0x00,0x41,0x7F,0x41,0x00} },
    { 'J', {0x20,0x40,0x41,0x3F,0x01} },
    { 'K', {0x7F,0x08,0x14,0x22,0x41} },
    { 'L', {0x7F,0x40,0x40,0x40,0x40} },
    { 'M', {0x7F,0x02,0x0C,0x02,0x7F} },
    { 'N', {0x7F,0x04,0x08,0x10,0x7F} },
    { 'O', {0x3E,0x41,0x41,0x41,0x3E} },
    { 'P', {0x7F,0x09,0x09,0x09,0x06} },
    { 'Q', {0x3E,0x41,0x51,0x21,0x5E} },
    { 'R', {0x7F,0x09,0x19,0x29,0x46} },
    { 'S', {0x46,0x49,0x49,0x49,0x31} },
    { 'T', {0x01,0x01,0x7F,0x01,0x01} },
    { 'U', {0x3F,0x40,0x40,0x40,0x3F} },
    { 'V', {0x1F,0x20,0x40,0x20,0x1F} },
    { 'W', {0x3F,0x40,0x38,0x40,0x3F} },
    { 'X', {0x63,0x14,0x08,0x14,0x63} },
    { 'Y', {0x07,0x08,0x70,0x08,0x07} },
    { 'Z', {0x61,0x51,0x49,0x45,0x43} },
};

// 不在表里的字符画成方框，而不是空白 —— 空白会让人以为"少了个字符"，
// 方框能立刻发现"这个符号没做字模"
const quint8* oledGlyphOf(QChar ch)
{
    static const quint8 kBox[5] = {0x7F,0x41,0x41,0x41,0x7F};
    const char c = ch.toUpper().toLatin1();
    const int n = int(sizeof(kOledFont) / sizeof(kOledFont[0]));
    for (int i = 0; i < n; ++i) {
        if (kOledFont[i].c == c)
            return kOledFont[i].col;
    }
    return kBox;
}

} // namespace

bool SensorBus::oledProbe()
{
#if !defined(Q_OS_UNIX)
    return false;
#else
    if (!m_ready)
        return false;
    i2cStart();
    const int nack = i2cWrite(kOledAddr << 1);
    i2cStop();
    return nack == 0;      // i2cWrite 返回 SDA 电平：0 = 从机拉低 = ACK
#endif
}

void SensorBus::oledCmd(quint8 c)
{
    oledCmds(&c, 1);
}

void SensorBus::oledCmds(const quint8* p, int n)
{
#if defined(Q_OS_UNIX)
    if (!m_ready || !p || n <= 0)
        return;
    i2cStart();
    if (i2cWrite(kOledAddr << 1)) { i2cStop(); return; }
    i2cWrite(0x00);                 // 控制字节：后面全是命令
    for (int i = 0; i < n; ++i)
        i2cWrite(p[i]);
    i2cStop();
#else
    Q_UNUSED(p);
    Q_UNUSED(n);
#endif
}

void SensorBus::oledData(const quint8* p, int n)
{
#if defined(Q_OS_UNIX)
    if (!m_ready || !p || n <= 0)
        return;
    i2cStart();
    if (i2cWrite(kOledAddr << 1)) { i2cStop(); return; }
    i2cWrite(0x40);                 // 控制字节：后面全是显存数据
    for (int i = 0; i < n; ++i)
        i2cWrite(p[i]);
    i2cStop();
#else
    Q_UNUSED(p);
    Q_UNUSED(n);
#endif
}

bool SensorBus::oledInit()
{
    if (m_oledOk)
        return true;
    if (!m_ready) {
        m_lastError = QStringLiteral("SensorBus 未就绪，无法初始化 OLED");
        return false;
    }

    if (!oledProbe()) {
        m_lastError = QStringLiteral("OLED 0x3C 无应答（查 VCC=3V3 / GND / SCK=CN3p29 / SDA=CN3p31）");
        LogUtil::warn("传感器", m_lastError);
        return false;
    }

    // 初始化序列（与 tools/ssd1306_test.c 完全一致 —— 那份是实测通过的）
    //   0x8D,0x14  开内部电荷泵（★ 不开就全黑，这是最常见的"不亮"原因）
    //   0x20,0x02  页寻址模式（每页 8 像素，写一行只需设一次页地址）
    //   0xA1/0xC8  列反向 / 行反向（模块常见的装法，正着装就正着显）
    //   0xAF       显示开
    static const quint8 kInit[] = {
        0xAE,              // 先关显示，改配置过程中不闪
        0xD5, 0x80,        // 时钟分频
        0xA8, 0x3F,        // 复用率 = 64
        0xD3, 0x00,        // 显示偏移 0
        0x40,              // 起始行 0
        0x8D, 0x14,        // ★ 电荷泵开
        0x20, 0x02,        // 页寻址
        0xA1,              // 段重映射（左右）
        0xC8,              // 扫描方向（上下）
        0xDA, 0x12,        // COM 引脚配置
        0x81, 0xCF,        // 对比度
        0xD9, 0xF1,        // 预充电周期
        0xDB, 0x40,        // VCOMH
        0xA4,              // 显示跟随显存
        0xA6,              // 正常（非反白）
        0xAF               // 显示开
    };
    oledCmds(kInit, int(sizeof(kInit)));

    m_oledOk = true;
    m_oledCacheValid = false;

    // 全屏清黑：上电瞬间显存是随机的，不清会看到一片雪花
    quint8 zero[128];
    for (int i = 0; i < 128; ++i) zero[i] = 0;
    for (int page = 0; page < 8; ++page) {
        oledCmd(static_cast<quint8>(0xB0 | page));
        oledCmd(0x00);
        oledCmd(0x10);
        oledData(zero, 128);
    }

    LogUtil::info("传感器", QStringLiteral("OLED 0x3C 初始化完成（128x64，页寻址）"));
    return true;
}

void SensorBus::oledClear()
{
    if (!m_oledOk)
        return;
    quint8 zero[128];
    for (int i = 0; i < 128; ++i) zero[i] = 0;
    for (int page = 0; page < 8; ++page) {
        oledCmd(static_cast<quint8>(0xB0 | page));
        oledCmd(0x00);
        oledCmd(0x10);
        oledData(zero, 128);
    }
    m_oledCache.clear();
    m_oledCacheValid = true;    // 显存已全黑，缓存也按"全空"算
    for (int i = 0; i < 8; ++i) m_oledCache << QString();
}

void SensorBus::oledRenderLine(int page, const QString& text)
{
    if (page < 0 || page > 7)
        return;

    quint8 buf[128];
    for (int i = 0; i < 128; ++i) buf[i] = 0;

    // 128 列 / (5 列字 + 1 列间隔) = 21 个字符，剩 2 列留白
    int col = 0;
    for (int i = 0; i < 21 && col < 127; ++i) {
        const QChar ch = (i < text.size()) ? text.at(i) : QChar(QLatin1Char(' '));
        const quint8* g = oledGlyphOf(ch);
        for (int k = 0; k < 5 && col < 127; ++k)
            buf[col++] = g[k];
        if (col < 127)
            buf[col++] = 0x00;      // 字间距
    }

    oledCmd(static_cast<quint8>(0xB0 | (page & 0x07)));   // 页地址
    oledCmd(0x00);                                        // 列地址低 4 位
    oledCmd(0x10);                                        // 列地址高 4 位
    oledData(buf, 128);
}

void SensorBus::oledShowLines(const QStringList& lines)
{
    if (!m_oledOk)
        return;

    for (int page = 0; page < 8; ++page) {
        const QString t = (page < lines.size()) ? lines.at(page) : QString();
        if (m_oledCacheValid && page < m_oledCache.size() && m_oledCache.at(page) == t)
            continue;       // 这行没变：省掉 128 字节的 I2C 传输
        oledRenderLine(page, t);
    }

    m_oledCache = lines;
    while (m_oledCache.size() < 8)
        m_oledCache << QString();
    m_oledCacheValid = true;
}
