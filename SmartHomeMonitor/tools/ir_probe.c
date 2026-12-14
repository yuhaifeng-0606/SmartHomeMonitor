/*
 * 红外接收器信号探测（不做协议解码，只看有没有脉冲）
 *   OUT = gpio114 = GPIO4_IO18 (CN3 pin20)
 *
 * 用途：判断红外模块到底有没有输出，绕开"空闲电平是高还是低"的争议。
 *   无遥控信号 -> 每秒跳变 0 次
 *   按遥控器   -> 每秒跳变几十~上百次（38kHz 载波解调后的脉冲串）
 *
 * 编译： gcc -O2 -o ir_probe ir_probe.c
 * 运行： ./ir_probe [秒数]     默认 15 秒
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO1_BASE 0x0209C000
#define OFF_GDIR   0x04
#define OFF_PSR    0x08
#define PIN_IR     22

static volatile uint32_t *g;

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

int main(int argc, char **argv)
{
    int secs = (argc > 1) ? atoi(argv[1]) : 15;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO1_BASE);

    /* 设为输入 */
    g[OFF_GDIR / 4] &= ~(1u << PIN_IR);

    printf("IR probe on gpio22 (GPIO1_IO22, CN3 pin19), %d 秒\n", secs);
    printf("请在这段时间内按遥控器按键\n\n");

    int total = 0;
    for (int s = 0; s < secs; s++) {
        int cnt = 0;
        int last = (g[OFF_PSR / 4] >> PIN_IR) & 1;
        double t0 = now_us();
        while (now_us() - t0 < 1000000.0) {
            int v = (g[OFF_PSR / 4] >> PIN_IR) & 1;
            if (v != last) { cnt++; last = v; }
        }
        total += cnt;
        printf("  第 %2d 秒: 电平跳变 %d 次\n", s + 1, cnt);
        fflush(stdout);
    }

    printf("\n合计跳变 %d 次\n", total);
    if (total == 0)
        printf("判定: 无任何脉冲 -> 模块没输出（供电/接线/模块损坏）\n");
    else
        printf("判定: 检测到脉冲 -> 模块工作正常，可以写 NEC 解码\n");
    return total > 0 ? 0 : 2;
}
