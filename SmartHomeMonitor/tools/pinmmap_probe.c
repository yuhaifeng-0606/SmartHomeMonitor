/* pinmmap_probe.c —— 检查 mmap 直驱 GPIO 是否真正作用到引脚
 * 关键点：写 DR 后读 PSR（引脚实际状态）。若 PSR 与 DR 不一致，
 * 说明该脚没有被复用到 GPIO 功能（mux 不对），输出无效。
 * 对照：同时扫描 IOMUXC mux 寄存器，看脚当前是哪个 ALT 功能。
 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>

static int fd;

static volatile uint32_t* mapbank(unsigned base)
{
    void* p = mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, base);
    if (p == MAP_FAILED) { perror("mmap"); return 0; }
    return (volatile uint32_t*)p;
}

static void pin(volatile uint32_t* g, int bit, int val, const char* tag)
{
    uint32_t d = g[1];
    if (val) d |= (1u << bit); else d &= ~(1u << bit);
    g[1] = d;                       /* GDIR = 输出 */
    uint32_t r = g[0];
    if (val) r |= (1u << bit); else r &= ~(1u << bit);
    g[0] = r;                       /* DR */
    usleep(2000);
    printf("  %-10s bit%-3d want=%d  GDIR=%u DR=%u PSR=%u %s\n",
           tag, bit, val,
           (g[1] >> bit) & 1, (g[0] >> bit) & 1, (g[2] >> bit) & 1,
           (((g[2] >> bit) & 1) == (uint32_t)val) ? "OK" : "*** 引脚没跟上 ***");
    fflush(stdout);
}

int main(void)
{
    fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint32_t* g1 = mapbank(0x0209C000);
    volatile uint32_t* g4 = mapbank(0x020A8000);
    volatile uint32_t* g5 = mapbank(0x020AC000);
    volatile uint32_t* iom = mapbank(0x020E0000);
    if (!g1 || !g4 || !g5 || !iom) return 1;

    printf("=== IOMUXC mux 扫描 (0x180~0x1D4, 值 5 通常是 ALT5=GPIO) ===\n");
    for (int off = 0x180; off <= 0x1D4; off += 4)
        printf("  IOMUXC+0x%03X = %u\n", off, iom[off / 4]);
    printf("  (已确认 DATA02/03/04 = 0x1BC/0x1C0/0x1C4 应为 5)\n\n");

    printf("=== GPIO4_IO18 = gpio114 蜂鸣器（1=静音）===\n");
    pin(g4, 18, 1, "buzzer");
    pin(g4, 18, 0, "buzzer");
    pin(g4, 18, 1, "buzzer");       /* 收尾：静音 */

    printf("=== GPIO1_IO18 = gpio18 风扇（1=转 0=停）===\n");
    pin(g1, 18, 0, "fan");
    pin(g1, 18, 1, "fan");
    pin(g1, 18, 0, "fan");          /* 收尾：停 */

    printf("=== GPIO5_IO04/05 = gpio132/133 数码管 DIO/CLK ===\n");
    pin(g5, 4, 0, "tm-dio");
    pin(g5, 5, 0, "tm-clk");

    printf("\n=== 当前寄存器快照 ===\n");
    printf("  GPIO1 DR=0x%08X GDIR=0x%08X PSR=0x%08X\n", g1[0], g1[1], g1[2]);
    printf("  GPIO4 DR=0x%08X GDIR=0x%08X PSR=0x%08X\n", g4[0], g4[1], g4[2]);
    printf("  GPIO5 DR=0x%08X GDIR=0x%08X PSR=0x%08X\n", g5[0], g5[1], g5[2]);
    close(fd);
    return 0;
}
