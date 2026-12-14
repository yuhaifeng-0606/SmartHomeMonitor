/*
 * ir_drive.c —— 判断 gpio22 是"外部被拉死"还是"这个 bit 根本没接到 pad"
 *
 * 思路：gpio18(LED) 是同一 GPIO1 bank 里已知正常的输出脚，拿它做基准。
 *   若 gpio18 的 DR 能改变 PSR  -> GPIO1 模块与 PSR 通路正常
 *   再由 gpio22 输出高能否读到 1 -> 判断外部是否强下拉/短路
 *
 * 安全性：输出高只保持约 200us 后立刻恢复 GDIR/DR 原值。
 *   i.MX GPIO 驱动约 40Ω，200us 即使对地短路能量也极小，不会烧。
 *   LED 会闪一下，属正常。
 *
 * 编译： gcc -O2 -o ir_drive ir_drive.c
 * 运行： ./ir_drive
 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO1_BASE 0x0209C000u
#define OFF_DR     0x00
#define OFF_GDIR   0x04
#define OFF_PSR    0x08
#define PAGE       0x1000u

static volatile uint32_t *g;

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static void spin_us(double us)
{
    double t0 = now_us();
    while (now_us() - t0 < us)
        ;
}

static int psr(int bit) { return (int)((g[OFF_PSR / 4] >> bit) & 1u); }

static void test_one(const char *name, int bit)
{
    g[OFF_GDIR / 4] |= (1u << bit);      /* 输出 */
    g[OFF_DR / 4] &= ~(1u << bit);       /* 驱动低 */
    spin_us(200);
    int lo = psr(bit);
    g[OFF_DR / 4] |= (1u << bit);        /* 驱动高 */
    spin_us(200);
    int hi = psr(bit);
    printf("  %-10s (bit%-2d)  驱动低时PSR=%d  驱动高时PSR=%d  %s\n",
           name, bit, lo, hi,
           (lo == 0 && hi == 1) ? "通路正常" :
           (lo == 0 && hi == 0) ? "★驱动高也读0：外部强下拉/短路，或此 bit 未接 pad" : "异常");
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = (volatile uint32_t *)mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
                                  MAP_SHARED, fd, GPIO1_BASE);
    if (g == MAP_FAILED) { perror("mmap"); return 1; }

    uint32_t old_gdir = g[OFF_GDIR / 4];
    uint32_t old_dr   = g[OFF_DR / 4];
    printf("[ir_drive] 原值 GDIR=0x%08X DR=0x%08X\n", old_gdir, old_dr);
    printf("[ir_drive] 先做静态电平：bit18(LED)=%d  bit22(IR)=%d\n",
           psr(18), psr(22));

    printf("[ir_drive] 驱动测试（各 200us，LED 会闪）：\n");
    test_one("LED", 18);
    test_one("IR",  22);

    /* 恢复 */
    g[OFF_DR / 4]   = old_dr;
    g[OFF_GDIR / 4] = old_gdir;
    __sync_synchronize();
    printf("[ir_drive] 已恢复 GDIR=0x%08X DR=0x%08X，bit22 现在=%d\n",
           g[OFF_GDIR / 4], g[OFF_DR / 4], psr(22));
    close(fd);
    return 0;
}
