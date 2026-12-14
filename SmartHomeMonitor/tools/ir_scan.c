/*
 * ir_scan.c —— 全 GPIO 扫描 v2：找出按键时真正在跳的脚，并判定是不是红外脉冲
 *
 * v1 的两个毛病（2026-12-08 实测踩到）：
 *   1) gpio 编号算错：只扫了 GPIO1/4/5，却用 i*32+k 当绝对编号，
 *      于是 GPIO4 的 bit0（真编号 96）被印成了 "gpio32"。
 *   2) 只给边沿总数，分不清"红外突发脉冲"和"板载周期信号"。
 *
 * v2：
 *   - 覆盖 GPIO1~GPIO5 全部 160 个脚，编号严格 = bank*32+bit
 *   - 记跳变脚的边沿时间戳，输出前若干个间隔，看是不是 NEC 的
 *     9ms 引导 + 560us/1690us 位宽；均匀几十 ms 一跳的是别的东西
 *
 * 只读 PSR，不改方向/电平，不影响 LED、继电器、数码管。
 *
 * 编译： gcc -O2 -o ir_scan ir_scan.c
 * 运行： ./ir_scan [秒数]     默认 60
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>

#define NPIN      160
#define OFF_PSR   0x08
#define MAXEDGE   200

static const unsigned int BASES[5] = {
    0x0209C000u, 0x020A0000u, 0x020A4000u, 0x020A8000u, 0x020AC000u
};

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static const char *pin_name(int g)
{
    switch (g) {
    case 18:  return "LED";
    case 22:  return "IR 红外（本应在此）";
    case 25:  return "Relay2";
    case 26:  return "Echo";
    case 27:  return "Trig";
    case 113: return "Servo";
    case 117: return "I2C1_SCL";
    case 118: return "I2C1_SDA";
    case 119: return "DHT11";
    case 120: return "PIR 人体红外";
    case 121: return "Fan";
    case 128: return "Buzzer";
    case 130: return "Relay1";
    case 132: return "TM_DIO";
    case 133: return "TM_CLK";
    default:  return "";
    }
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 60;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint32_t *b[5];
    for (int i = 0; i < 5; i++) {
        b[i] = (volatile uint32_t *)mmap(NULL, 0x1000, PROT_READ,
                                         MAP_SHARED, fd, BASES[i]);
        if (b[i] == MAP_FAILED) { perror("mmap"); return 1; }
    }

    static long edges[NPIN];
    static int  last[NPIN];
    static double tstamp[NPIN][MAXEDGE];
    static int  tcount[NPIN];

    unsigned int cur[5];
    for (int i = 0; i < 5; i++)
        cur[i] = b[i][OFF_PSR / 4];
    for (int g = 0; g < NPIN; g++)
        last[g] = (int)((cur[g / 32] >> (g % 32)) & 1u);

    printf("[ir_scan] 起始 PSR:");
    for (int i = 0; i < 5; i++)
        printf(" G%d=0x%08X", i + 1, cur[i]);
    printf("\n[ir_scan] gpio22 当前电平 = %d（HX1838 空闲应为 1）\n", last[22]);
    printf("[ir_scan] 请按遥控器 0 1 2（每键停 1 秒），采样 %d 秒……\n", secs);
    fflush(stdout);

    double t_end = now_us() + secs * 1e6;

    while (now_us() < t_end) {
        for (int i = 0; i < 5; i++) {
            unsigned int v = b[i][OFF_PSR / 4];
            if (v == cur[i])
                continue;
            double t = now_us();
            unsigned int diff = v ^ cur[i];
            for (int k = 0; k < 32; k++) {
                if (!((diff >> k) & 1u))
                    continue;
                int g = i * 32 + k;
                last[g] = (int)((v >> k) & 1u);
                edges[g]++;
                if (tcount[g] < MAXEDGE)
                    tstamp[g][tcount[g]++] = t;
            }
            cur[i] = v;
        }
    }

    printf("\n=== 跳变统计（只列有跳变的）===\n");
    int any = 0;
    for (int g = 0; g < NPIN; g++) {
        if (!edges[g])
            continue;
        any = 1;
        printf("gpio%-3d  edges=%-6ld 末电平=%d  %s\n", g, edges[g], last[g], pin_name(g));
        /* 时间间隔：红外是突发（帧内 0.5~9ms，帧间几十 ms），周期信号很均匀 */
        int m = tcount[g] < 24 ? tcount[g] : 24;
        printf("        间隔(us):");
        for (int j = 1; j < m; j++)
            printf(" %d", (int)(tstamp[g][j] - tstamp[g][j - 1]));
        printf("\n");
    }
    if (!any)
        printf("（一个脚都没动）\n");

    printf("\n[ir_scan] gpio22 总跳变 %ld 次\n", edges[22]);
    close(fd);
    return 0;
}
