// gpio_drive_test.c —— 引脚是否真能驱动（不需要用户观察）
//
// 原理：把引脚设成输出写 0 → 再切回输入读 PSR（pad 实际电平），应读到 0；
//       设成输出写 1 → 切回输入读 PSR，应读到 1。
//       若两次读到相同值，说明 DR 根本没到 pad（引脚被复用成别的功能）。
//
// 用法： ./gpio_drive_test 18 25 113 121 130 132 133 116 27
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO1_BASE 0x0209C000u
#define GPIO4_BASE 0x020A8000u
#define GPIO5_BASE 0x020AC000u

static volatile uint32_t* gpio1;
static volatile uint32_t* gpio4;
static volatile uint32_t* gpio5;

static volatile uint32_t* bank_of(int pin, int* bit)
{
    if (pin < 32)  { *bit = pin - 0;  return gpio1; }
    if (pin < 128) { *bit = pin - 96; return gpio4; }
    { *bit = pin - 128; return gpio5; }
}

static void msleep(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

int main(int argc, char** argv)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    gpio1 = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO1_BASE);
    gpio4 = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);
    gpio5 = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO5_BASE);
    if (gpio1 == MAP_FAILED || gpio4 == MAP_FAILED || gpio5 == MAP_FAILED) {
        perror("mmap"); return 1;
    }

    printf("%-5s %-6s %-6s %-6s %s\n", "pin", "write0", "write1", "write0", "结论");
    for (int i = 1; i < argc; ++i) {
        int pin = atoi(argv[i]);
        int bit; volatile uint32_t* g = bank_of(pin, &bit);
        uint32_t m = 1u << bit;

        int rd[3];
        for (int k = 0; k < 3; ++k) {
            int v = (k % 2 == 0) ? 0 : 1;          // 0,1,0
            g[1] |= m;                             // GDIR=out
            if (v) g[0] |= m; else g[0] &= ~m;      // DR
            msleep(2);
            g[1] &= ~m;                            // GDIR=in，读 pad 真实电平
            msleep(2);
            rd[k] = (g[2] & m) ? 1 : 0;
        }
        g[1] |= m;                                  // 收尾设回输出
        g[0] &= ~m;                                 // 默认低
        printf("%-5d %-6d %-6d %-6d %s\n", pin, rd[0], rd[1], rd[2],
               (rd[0]==0 && rd[1]==1) ? "可驱动(是GPIO)" : "不可驱动(复用未切到GPIO)");
    }
    munmap((void*)gpio1, 0x1000); munmap((void*)gpio4, 0x1000); munmap((void*)gpio5, 0x1000);
    close(fd);
    return 0;
}
