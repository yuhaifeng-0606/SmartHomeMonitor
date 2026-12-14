#ifndef SENSORBUS_H
#define SENSORBUS_H

// ============================================================
//  SensorBus —— 传感器/执行器的底层访问（单例）
//
//  为什么不用 sysfs：
//    sysfs 单次读写 50~200us，而软件 I2C 100kHz 要求 5us 级时序，
//    DHT11 的单总线边沿判断也只有几十 us 的窗口。sysfs 完全跑不通，
//    必须 mmap 直接读 GPIO 的 DR / GDIR / PSR 寄存器。
//
//  引脚依据 docs/SENSOR-BRINGUP.md 的「新接线总表（板子实测修订）」：
//    GPIO1 bank：Trig=27  Echo=26  （风扇=18）
//    GPIO4 bank：SCL=21  SDA=22  DHT=23  PIR=24  （蜂鸣器=18 舵机=17 继电器3=25）
//    GPIO5 bank：LED=0  继电器1=2 数码管DIO=4 CLK=5 （继电器2=25 在 GPIO1）
//
//  Linux gpio 编号 = (bank-1)*32 + pin，寄存器基址：
//    GPIO1 0x0209C000 / GPIO4 0x020A8000 / GPIO5 0x020AC000
//
//  ★ 只有 unix 分支才真正读硬件。Windows 下所有方法返回 false，
//    界面显示"未启用"，保证调试机不配环境也能编译。
// ============================================================

#include <QString>
#include <QStringList>
#include <QtGlobal>

// 一次采集的完整结果（环境页 / 报警判定共用）
struct SensorSample
{
    bool   validDht   = false;    // 温湿度本次是否读到
    int    tempC      = 0;
    int    humidity   = 0;

    bool   validAds   = false;    // 四路模拟量本次是否读到
    double smokeV     = 0;        // A0 MQ-2 烟雾（经 10K+10K 分压）
    double flameV     = 0;        // A1 HW-484 火焰（无火高、着火降低）
    double rainV      = 0;        // A2 MH-RD 雨滴（无水高、淋雨降低）
    double lightV     = 0;        // A3 光敏

    bool   validDist  = false;    // 超声波本次是否测到有效值
    double distanceCm = 0;

    int    pir        = 0;        // 1 = 检测到人体
    qint64 timestamp  = 0;        // 采集时刻（ms since epoch）
};

class SensorBus
{
public:
    // ---- 引脚号（Linux gpio 编号，唯一来源；.cpp 里 kPinXxx 只是它的别名）----
    enum Pin {
        PinScl = 117,   // GPIO4_IO21  CN3 p29
        PinSda = 118,   // GPIO4_IO22  CN3 p31
        PinDht = 119,   // GPIO4_IO23  CN3 p16
        PinPir = 120,   // GPIO4_IO24  CN3 p36
        PinTrig = 27,   // GPIO1_IO27  CN3 p7
        PinEcho = 26,   // GPIO1_IO26  CN3 p37
        PinIr = 22,     // GPIO1_IO22  CN3 p19（HX1838 红外接收 OUT）
        PinBuzzer = 128,// GPIO5_IO00  CN4 p16（低电平响）
        PinLed = 18,    // GPIO1_IO18  CN3 p26（LED 模块 IN，高电平亮）
        PinFan = 121,   // GPIO4_IO25  CN3 p35（继电器 T1，高电平吸合=转）
        PinRelay1 = 130,// GPIO5_IO02  CN4 p18（最左）
        PinRelay2 = 25, // GPIO1_IO25  CN3 p10（中）
        PinServo = 113, // GPIO4_IO17  CN3 p22
        PinTmDio = 132, // GPIO5_IO04  CN4 p20
        PinTmClk = 133  // GPIO5_IO05  CN4 p21
    };

    static SensorBus* instance();
    static void destroy();

    // 打开 /dev/mem 并 mmap 三个 bank。幂等，可重复调用。
    bool init();
    bool isReady() const { return m_ready; }

    // 本机是否支持硬件访问（Windows 调试机为 false）
    static bool hardwareAvailable();

    // ---- 输入 ----
    bool readDht11(int* tempC, int* humidity);   // 两次调用间隔须 >= 2s
    bool readAds4(double v[4]);                  // 顺序：烟雾/火焰/雨滴/光敏
    bool readDistance(double* cm);               // 有效范围 2~400cm
    int  readPir();                              // 0/1，读不到返回 -1
    bool readIrNec(quint32* code);               // NEC 红外码（阻塞，约 120ms 超时）

    // ---- 输出（一期先只有蜂鸣器静音复位，二期扩展）----
    void setPin(int gpio, bool high);
    int  readPin(int gpio);                      // 回读实际电平，-1 = 失败
    // 舵机：每次调用在 0° 与 90° 之间切换（0↔90 往返，保证每次都有可见动作）。
    // 返回切换后的角度；-1 = 不可用（非 Linux 或引脚未初始化）。
    int  servoToggle();
    int  servoAngle() const { return m_servoAngle; }   // 当前角度 0/90（小程序上报用）

    // ---- 输出：TM1637 四位数码管（CLK=gpio133 / DIO=gpio132）----
    // 注意：数码管不会自己亮，必须程序周期性送段码，否则永远是黑的。
    void tm1637ShowTh(int tempC, int hum);       // 前两位温度、后两位湿度，如 "26.73"；越界显示 "----"
    void tm1637ShowDigits(const quint8 seg[4], int bright = 5);

    // ---- 输出：SSD1306 0.96" OLED（128x64，软件 I2C，与 ADS1115 同总线）----
    //  为什么之前"OLED 不亮"：tools/ssd1306_test.c 只证明**硬件和接线**是通的，
    //  主程序里从来没有初始化过它 —— 屏没收到 0xAF（显示开）命令，当然全黑。
    //  这里把驱动做进来，SensorHub 每 2s 刷一次状态。
    //
    //  地址 0x3C，与 ADS1115(0x48) 共总线：同一条总线上的两个从机，只要
    //  访问是串行的（都在采集线程里顺序调用），不会打架。
    bool oledInit();                             // 探测 0x3C + 初始化序列，返回是否成功
    bool oledReady() const { return m_oledOk; }
    void oledClear();                            // 全屏清黑
    // 显示若干行（最多 8 行，每行 21 个 6x8 字符）。内部做行级脏检查：
    // 只有内容变了的那一行才重写，整屏 1024 字节的 I2C 传输能省掉大半。
    void oledShowLines(const QStringList& lines);

    // 启动时把所有用到的引脚下成安全态：输出类全低（蜂鸣器为高=静音）
    void applySafeState();

    QString lastError() const { return m_lastError; }

private:
    SensorBus();
    SensorBus(const SensorBus&) = delete;
    SensorBus& operator=(const SensorBus&) = delete;

    static SensorBus* m_instance;

    // 寄存器操作
    void  pinDir(int gpio, bool out);
    void  pinWrite(int gpio, bool high);
    int   pinRead(int gpio);
    volatile quint32* bankOf(int gpio) const;
    void  delayUs(int us);
    double nowUs() const;

    // 软件 I2C
    void scl(int v);
    void sda(int v);
    void sdaInput();
    void i2cStart();
    void i2cStop();
    int  i2cWrite(quint8 b);
    quint8 i2cRead(bool ack);
    int  adsWrite(quint8 reg, quint16 v);
    int  adsRead(quint8 reg, quint16* out);
    int  adsReadChannel(int ch, quint16* raw);

    // DHT11
    int  waitLevel(int pin, int level, double timeoutUs);
    bool dht11Read(quint8 d[5]);

    // TM1637（类 I2C 时序）
    void tmClk(int v);
    void tmDio(int v);
    void tmDioInput();
    void tmStart();
    void tmStop();

    // SSD1306（普通 I2C，复用上面的 scl/sda/i2cStart/i2cWrite/i2cStop）
    bool oledProbe();                            // 写一条命令看 ACK，不初始化
    void oledCmd(quint8 c);                      // 控制字节 0x00 + 1 条命令
    void oledCmds(const quint8* p, int n);
    void oledData(const quint8* p, int n);        // 控制字节 0x40 + n 字节显存
    void oledRenderLine(int page, const QString& text);   // 单页（8 像素高）写一行字
    int  tmWrite(quint8 b);

    volatile quint32* m_gpio1 = nullptr;
    volatile quint32* m_gpio4 = nullptr;
    volatile quint32* m_gpio5 = nullptr;
    int  m_memFd = -1;
    bool m_ready = false;
    QString m_lastError;
    int  m_servoAngle = 0;      // 舵机当前位置（0/90），用于 servoToggle 往返

    // SSD1306 状态
    bool m_oledOk = false;      // 0x3C 是否应答过
    QStringList m_oledCache;    // 上次写进屏的 8 行内容（脏检查用：只重写变化的行）
    bool m_oledCacheValid = false;
};

#endif // SENSORBUS_H
