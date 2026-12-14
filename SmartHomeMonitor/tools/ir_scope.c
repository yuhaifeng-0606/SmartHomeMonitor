/*
 * ir_scope.c v2 —— 任意 GPIO 上的红外脉宽诊断 + NEC 解码
 *
 * v1 写死 gpio22，实测该脚恒低（有 100K 上拉也拉不起来），而全脚扫描发现
 * gpio96 在按键时跳变。所以把引脚变成参数，直接把码解出来。
 *
 * 用法： ./ir_scope <gpio编号> [秒数]
 *        ./ir_scope 96 180      在 gpio96 上抓 180 秒
 *        ./ir_scope 22 60       在 gpio22 上抓
 *
 * NEC 特征（HX1838 输出反相：空闲高，载波低）：
 *   9ms 低 + 4.5ms 高 + 32bit（bit0 = 560us低+560us高，bit1 = 560us低+1690us高）
 *   收满 66 段（引导2段 + 32位×2段）才算一帧。
 *   帧边界 = "高电平持续超过 5ms"（NEC 最长高电平是引导 4.5ms）。
 *
 * 校验：code 的 addr 与 ~addr、cmd 与 ~cmd 必须互为反码，
 *       对不上就说明位对齐或时序有问题，不会当作正确码输出。
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define OFF_GDIR 0x04
#define OFF_PSR  0x08
#define PAGE     0x1000u
#define MAXE     400

static const unsigned int BASES[5] = {
    0x0209C000u, 0x020A0000u, 0x020A4000u, 0x020A8000u, 0x020AC000u
};

static volatile uint32_t *g_bank;
static int g_bit;

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static inline int lvl(void)
{
    return (int)((g_bank[OFF_PSR / 4] >> g_bit) & 1u);
}

static void dump_frame(const int *lv, const double *dur, int n, int idx)
{
    if (n >= 66 && dur[0] > 6000.0 && dur[0] < 14000.0) {
        unsigned int v = 0;
        int bad = 0;
        for (int b = 0; b < 32; b++) {
            double hi = dur[3 + 2 * b];
            if (hi < 300.0 || hi > 2500.0)
                bad++;
            if (hi > 1000.0) v |= (1u << b);
        }
        int ck1 = (((v & 0xff) ^ ((v >> 8) & 0xff)) == 0xff);
        int ck2 = ((((v >> 16) & 0xff) ^ ((v >> 24) & 0xff)) == 0xff);
        printf("帧%-3d 引导低%4dus 高%4dus 位宽异常%2d  "
               "code=0x%08x addr=0x%02x cmd=0x%02x %s\n",
               idx, (int)dur[0], (int)dur[1], bad, v,
               v & 0xff, (v >> 16) & 0xff,
               (bad == 0 && ck1 && ck2) ? "OK" : "★校验失败");
        if (bad || !ck1 || !ck2) {
            printf("      前 12 段:");
            for (int i = 0; i < (n < 12 ? n : 12); i++)
                printf(" %d%s", (int)dur[i], lv[i] ? "^" : "v");
            printf("\n");
        }
    } else {
        printf("帧%-3d 非 NEC（%d 段，首段 %dus）:",
               idx, n, (int)dur[0]);
        for (int i = 0; i < (n < 10 ? n : 10); i++)
            printf(" %d%s", (int)dur[i], lv[i] ? "^" : "v");
        printf("\n");
    }
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int gpio = argc > 1 ? atoi(argv[1]) : 22;
    int secs = argc > 2 ? atoi(argv[2]) : 120;
    if (gpio < 0 || gpio > 159) { fprintf(stderr, "gpio 0~159\n"); return 1; }

    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    int bankno = gpio / 32;
    g_bit = gpio % 32;
    g_bank = (volatile uint32_t *)mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
                                       MAP_SHARED, fd, BASES[bankno]);
    if (g_bank == MAP_FAILED) { perror("mmap"); return 1; }

    /* 只在本位为输出时才改成输入，绝不碰同 bank 其他位 */
    if (g_bank[OFF_GDIR / 4] & (1u << g_bit)) {
        g_bank[OFF_GDIR / 4] &= ~(1u << g_bit);
        printf("[ir_scope] gpio%d 原为输出，已改为输入\n", gpio);
    }

    printf("[ir_scope] gpio%d (GPIO%d_IO%02d) 当前电平=%d，采集 %d 秒\n",
           gpio, bankno + 1, g_bit, lvl(), secs);
    printf("[ir_scope] 请按遥控器，每键停 1 秒……\n");
    fflush(stdout);

    static int lvb[MAXE];
    static double dub[MAXE];
    int n = 0, frames = 0, edges = 0;
    int last = lvl();
    double t_last = now_us();
    double t_end = t_last + secs * 1e6;

    while (now_us() < t_end) {
        int v = lvl();
        if (v == last)
            continue;
        double t = now_us();
        double d = t - t_last;
        edges++;
        if (n < MAXE) { lvb[n] = last; dub[n] = d; n++; }
        if (v == 0 && last == 1 && d > 5000.0) {
            if (n > 4)
                dump_frame(lvb, dub, n, ++frames);
            n = 0;
        }
        t_last = t;
        last = v;
    }
    /* 时间到但最后一帧还留在缓冲里（没等到 5ms 空闲）也解一次 */
    if (n > 66)
        dump_frame(lvb, dub, n, ++frames);

    printf("[ir_scope] 结束：边沿 %d 次，帧 %d 个\n", edges, frames);
    if (!edges)
        printf("★ gpio%d 全程无跳变，这个脚上确实没信号\n", gpio);
    close(fd);
    return 0;
}
