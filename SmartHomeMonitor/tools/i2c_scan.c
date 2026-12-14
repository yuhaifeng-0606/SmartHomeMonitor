/*
 * 软件 I2C 总线扫描（i.MX6ULL，用户态 bit-bang）
 *
 * 引脚（按重排方案）：
 *   SCL = CSI_DATA0 = gpio117 = GPIO4_IO21  (CN3 pin29)
 *   SDA = CSI_DATA1 = gpio118 = GPIO4_IO22  (CN3 pin31)
 *
 * 为什么用 mmap：sysfs 单次读写 50~200us，100kHz 的 I2C 需要 5us 级时序，
 * 用 sysfs 完全跑不通，必须直接操作 GPIO4 寄存器。
 *
 * 编译： gcc -O2 -o i2c_scan i2c_scan.c
 * 运行： ./i2c_scan    （root，/dev/mem）
 *
 * 前置：不要用 sysfs export 117/118，否则 GDIR 会被 sysfs 抢改。
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO4_BASE 0x020A8000
#define OFF_DR     0x00
#define OFF_GDIR   0x04
#define OFF_PSR    0x08
#define PIN_SCL    21
#define PIN_SDA    22

static volatile uint32_t *g;

static void dly_us(int us)
{
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do {
        clock_gettime(CLOCK_MONOTONIC, &b);
    } while ((b.tv_sec - a.tv_sec) * 1000000LL + (b.tv_nsec - a.tv_nsec) / 1000 < us);
}

static void set_dir(int pin, int out)
{
    uint32_t x = g[OFF_GDIR / 4];
    if (out) x |=  (1u << pin);
    else     x &= ~(1u << pin);
    g[OFF_GDIR / 4] = x;
}

static void set_val(int pin, int v)
{
    uint32_t x = g[OFF_DR / 4];
    if (v) x |=  (1u << pin);
    else   x &= ~(1u << pin);
    g[OFF_DR / 4] = x;
}

static int get_val(int pin)
{
    return (g[OFF_PSR / 4] >> pin) & 1;
}

static void scl(int v) { set_dir(PIN_SCL, 1); set_val(PIN_SCL, v); }
static void sda(int v) { set_dir(PIN_SDA, 1); set_val(PIN_SDA, v); }
static void sda_in(void) { set_dir(PIN_SDA, 0); }

static void i2c_start(void)
{
    sda(1); scl(1); dly_us(5);
    sda(0); dly_us(5);      /* SCL 高时 SDA 下降 = START */
    scl(0); dly_us(5);
}

static void i2c_stop(void)
{
    sda(0); scl(1); dly_us(5);
    sda(1); dly_us(5);      /* SCL 高时 SDA 上升 = STOP */
}

/* 返回 0 = 收到 ACK */
static int i2c_write(uint8_t b)
{
    for (int i = 0; i < 8; i++) {
        sda((b & 0x80) ? 1 : 0);
        b <<= 1;
        dly_us(2); scl(1); dly_us(5); scl(0); dly_us(2);
    }
    sda_in(); dly_us(2);
    scl(1); dly_us(5);
    int nack = get_val(PIN_SDA);
    scl(0); dly_us(2);
    return nack;
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);
    if (g == MAP_FAILED) { perror("mmap"); return 1; }

    /* 总线空闲：SCL/SDA 都是高 */
    sda(1); scl(1); dly_us(20);

    printf("software I2C scan: SCL=gpio117(CN3 p29)  SDA=gpio118(CN3 p31)\n");
    int found = 0;
    for (int a = 0x08; a < 0x78; a++) {
        i2c_start();
        int nack = i2c_write((uint8_t)(a << 1));   /* 写方向 */
        i2c_stop();
        dly_us(100);
        if (nack == 0) {
            printf("  found device at 0x%02X\n", a);
            found++;
        }
    }
    printf("total: %d device(s)\n", found);
    if (found == 0)
        printf("no device: 检查 SDA/SCL 是否接反、模块是否供电、上拉是否存在\n");
    return found > 0 ? 0 : 2;
}
