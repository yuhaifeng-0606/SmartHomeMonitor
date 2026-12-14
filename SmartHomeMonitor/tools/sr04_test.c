/*
 * HC-SR04 超声波测距测试（i.MX6ULL / Linux sysfs + /dev/mem）
 *
 * 引脚（按重排方案）：
 *   Trig = UART3_RTS = gpio27 = GPIO1_IO27
 *   Echo = UART3_CTS = gpio26 = GPIO1_IO26（经 1K+2K 分压）
 *
 * 为什么不用 sysfs 读 Echo：sysfs 单次读约 50~100us，Echo 脉宽只有
 * 几百 us 到几 ms，用 sysfs 轮询误差太大。这里用 mmap 直接读 GPIO1
 * 的 PSR（引脚状态寄存器），单次读取 ~0.1us，精度足够。
 *
 * 编译： gcc -O2 -o sr04_test sr04_test.c
 * 运行： ./sr04_test          （需 root，/dev/mem）
 *
 * 前置： echo 27 > /sys/class/gpio/export; echo out > .../gpio27/direction
 *        echo 26 > /sys/class/gpio/export; echo in  > .../gpio26/direction
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO1_BASE 0x0209C000
#define PSR_OFF    0x08
#define PIN_TRIG   27
#define PIN_ECHO   26
#define CM_PER_US  0.0172        /* 340 m/s 往返 / 2 = 0.017 cm/us */

static volatile uint32_t *gpio;

static int wr(const char *path, const char *val)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    ssize_t r = write(fd, val, 1);
    close(fd);
    return r > 0 ? 0 : -1;
}

static double now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    gpio = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO1_BASE);
    if (gpio == MAP_FAILED) { perror("mmap"); close(fd); return 1; }

    printf("HC-SR04 test: Trig=gpio%d  Echo=gpio%d\n", PIN_TRIG, PIN_ECHO);
    printf("%-6s %-14s %-10s %s\n", "次数", "脉宽(us)", "距离(cm)", "判定");

    int ok = 0;
    for (int i = 1; i <= 5; i++) {
        /* 等 Echo 空闲（低） */
        double t0 = now_us();
        while (gpio[PSR_OFF / 4] & (1 << PIN_ECHO)) {
            if (now_us() - t0 > 60000) { printf("Echo 一直为高，模块异常\n"); break; }
        }

        /* 发 15us 以上的 Trig 脉冲（sysfs 写两次间隔约 100~300us，模块可接受） */
        wr("/sys/class/gpio/gpio27/value", "1");
        double t = now_us();
        while (now_us() - t < 15) ;
        wr("/sys/class/gpio/gpio27/value", "0");

        /* 等上升沿 */
        t0 = now_us();
        int got = 0;
        while (now_us() - t0 < 50000) {
            if (gpio[PSR_OFF / 4] & (1 << PIN_ECHO)) { got = 1; break; }
        }
        if (!got) { printf("%-6d %-14s %-10s %s\n", i, "-", "-", "无回波"); usleep(80000); continue; }

        double rise = now_us();
        /* 等下降沿 */
        while (gpio[PSR_OFF / 4] & (1 << PIN_ECHO)) {
            if (now_us() - rise > 30000) break;
        }
        double pulse = now_us() - rise;
        double cm = pulse * CM_PER_US;

        const char *verdict = (cm > 2.0 && cm < 400.0) ? "OK" : "超量程";
        if (cm > 2.0 && cm < 400.0) ok++;
        printf("%-6d %-14.1f %-10.1f %s\n", i, pulse, cm, verdict);

        usleep(80000);   /* 间隔 >=60ms */
    }
    printf("\n有效次数: %d / 5\n", ok);
    return ok > 0 ? 0 : 2;
}
