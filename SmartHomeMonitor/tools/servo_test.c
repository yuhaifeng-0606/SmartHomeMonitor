/*
 * SG90 舵机软件 PWM 测试（i.MX6ULL 用户态）
 *   PWM = gpio113 = GPIO4_IO17 (CN3 pin22)
 *
 * 舵机要求：50Hz（周期 20ms），脉宽 500~2500us 对应 0~180 度
 *   500us  = 0 度
 *   1500us = 90 度
 *   2500us = 180 度
 *
 * 注意：必须独立 5V 供电，外部电源负极与板 GND 共地，
 *       否则舵机抖动或把开发板拉复位。
 *
 * 编译： gcc -O2 -o servo_test servo_test.c
 * 运行： ./servo_test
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
#define PIN_SERVO  17
#define PERIOD_US  20000

static volatile uint32_t *g;

static void busy_us(int us)
{
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do {
        clock_gettime(CLOCK_MONOTONIC, &b);
    } while ((b.tv_sec - a.tv_sec) * 1000000LL + (b.tv_nsec - a.tv_nsec) / 1000 < us);
}

static void pulse(int high_us)
{
    uint32_t x = g[OFF_DR / 4];
    g[OFF_DR / 4] = x | (1u << PIN_SERVO);   /* 高电平 */
    busy_us(high_us);
    g[OFF_DR / 4] = x & ~(1u << PIN_SERVO);  /* 低电平 */
    busy_us(PERIOD_US - high_us);
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);

    /* 方向设为输出 */
    uint32_t dir = g[OFF_GDIR / 4];
    g[OFF_GDIR / 4] = dir | (1u << PIN_SERVO);

    printf("SG90 servo test: PWM=gpio113 (GPIO4_IO17, CN3 p22)\n");
    printf("50Hz, 500/1500/2500us -> 0/90/180 deg, 每个角度 2 秒\n\n");

    const int widths[3] = {500, 1500, 2500};
    const char *names[3] = {"0 度  (500us)", "90 度 (1500us)", "180 度(2500us)"};

    for (int a = 0; a < 3; a++) {
        printf("  -> %s\n", names[a]);
        fflush(stdout);
        for (int i = 0; i < 100; i++)     /* 100 × 20ms = 2 秒 */
            pulse(widths[a]);
        usleep(300000);
    }

    /* 回中位 90 度，保持一会 */
    printf("  -> 回到 90 度\n");
    fflush(stdout);
    for (int i = 0; i < 50; i++)
        pulse(1500);

    /* 释放为低，避免持续驱动发热 */
    pulse_set_low:
    g[OFF_DR / 4] &= ~(1u << PIN_SERVO);
    printf("完成（已停止输出）\n");
    return 0;
}
