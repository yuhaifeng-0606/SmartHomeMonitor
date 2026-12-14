/*
 * ADS1115 读写测试（软件 I2C，i.MX6ULL）
 *   SCL = gpio117 = GPIO4_IO21 (CN3 p29)
 *   SDA = gpio118 = GPIO4_IO22 (CN3 p31)
 *
 * 验证：① 读配置寄存器（双向通信）② 启动单次转换并读结果
 *
 * 编译： gcc -O2 -o ads1115_test ads1115_test.c
 * 运行： ./ads1115_test
 */
#include <stdio.h>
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
#define ADS_ADDR   0x48

static volatile uint32_t *g;

static void dly_us(int us) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do { clock_gettime(CLOCK_MONOTONIC, &b); }
    while ((b.tv_sec-a.tv_sec)*1000000LL + (b.tv_nsec-a.tv_nsec)/1000 < us);
}
static void set_dir(int pin, int out) {
    uint32_t x = g[OFF_GDIR/4];
    if (out) x |= (1u<<pin); else x &= ~(1u<<pin);
    g[OFF_GDIR/4] = x;
}
static void set_val(int pin, int v) {
    uint32_t x = g[OFF_DR/4];
    if (v) x |= (1u<<pin); else x &= ~(1u<<pin);
    g[OFF_DR/4] = x;
}
static int get_val(int pin) { return (g[OFF_PSR/4] >> pin) & 1; }

static void scl(int v) { set_dir(PIN_SCL,1); set_val(PIN_SCL,v); }
static void sda(int v) { set_dir(PIN_SDA,1); set_val(PIN_SDA,v); }
static void sda_in(void) { set_dir(PIN_SDA,0); }

static void i2c_start(void) { sda(1); scl(1); dly_us(5); sda(0); dly_us(5); scl(0); dly_us(5); }
static void i2c_stop(void)  { sda(0); scl(1); dly_us(5); sda(1); dly_us(5); }

static int i2c_write(uint8_t b) {
    for (int i = 0; i < 8; i++) {
        sda((b & 0x80) ? 1 : 0); b <<= 1;
        dly_us(2); scl(1); dly_us(5); scl(0); dly_us(2);
    }
    sda_in(); dly_us(2);
    scl(1); dly_us(5);
    int nack = get_val(PIN_SDA);
    scl(0); dly_us(2);
    return nack;
}

/* ack=1 表示本端回 ACK（拉低） */
static uint8_t i2c_read(uint8_t ack) {
    uint8_t b = 0;
    sda_in();
    for (int i = 0; i < 8; i++) {
        dly_us(2); scl(1); dly_us(5);
        b = (uint8_t)((b << 1) | get_val(PIN_SDA));
        scl(0); dly_us(2);
    }
    sda(ack ? 0 : 1);
    dly_us(2); scl(1); dly_us(5); scl(0); dly_us(2);
    sda_in();
    return b;
}

static int ads_write(uint8_t reg, uint16_t v) {
    i2c_start();
    if (i2c_write(ADS_ADDR<<1)) { i2c_stop(); return -1; }
    if (i2c_write(reg))         { i2c_stop(); return -1; }
    if (i2c_write(v >> 8))      { i2c_stop(); return -1; }
    if (i2c_write(v & 0xFF))    { i2c_stop(); return -1; }
    i2c_stop();
    return 0;
}

static int ads_read(uint8_t reg, uint16_t *out) {
    i2c_start();
    if (i2c_write((uint8_t)(ADS_ADDR<<1))) { i2c_stop(); return -1; }
    if (i2c_write(reg))                    { i2c_stop(); return -1; }
    i2c_start();                                   /* repeated start */
    if (i2c_write((uint8_t)((ADS_ADDR<<1)|1))) { i2c_stop(); return -1; }
    uint8_t hi = i2c_read(1);
    uint8_t lo = i2c_read(0);
    i2c_stop();
    *out = (uint16_t)((hi << 8) | lo);
    return 0;
}

int main(void) {
    int fd = open("/dev/mem", O_RDWR|O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);
    sda(1); scl(1); dly_us(20);

    uint16_t cfg = 0;
    printf("=== 1. 读配置寄存器(0x01) ===\n");
    if (ads_read(0x01, &cfg) == 0)
        printf("  config = 0x%04X  (上电默认应为 0x8583)\n", cfg);
    else
        printf("  读失败\n");

    printf("=== 2. 启动单次转换 AIN0-GND，PGA=±4.096V，128SPS ===\n");
    /* OS=1, MUX=000, PGA=001, MODE=1(单次), DR=100, COMP=11 */
    uint16_t cfg_write = 0x8000 | (0<<12) | (1<<9) | (1<<8) | (4<<5) | 3;
    printf("  写 config = 0x%04X\n", cfg_write);
    if (ads_write(0x01, cfg_write) != 0) { printf("  写失败\n"); return 1; }
    dly_us(12000);   /* 128SPS 一次约 7.8ms，留足 */

    uint16_t raw = 0;
    if (ads_read(0x00, &raw) == 0) {
        double volt = (int16_t)raw * 4.096 / 32768.0;
        printf("  转换值 = 0x%04X (%d)  -> %.4f V\n", raw, (int16_t)raw, volt);
    } else {
        printf("  读转换值失败\n");
    }

    uint16_t cfg2 = 0;
    if (ads_read(0x01, &cfg2) == 0)
        printf("=== 3. 回读 config = 0x%04X（OS 位应已清零，表示转换完成）\n", cfg2);
    return 0;
}
