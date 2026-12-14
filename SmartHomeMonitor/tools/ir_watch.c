/*
 * ir_watch - 毫秒级电平变化监视器
 * 用法: ./ir_watch <gpio编号> <秒数> [mux偏移(hex,可省略)]
 * 例:   ./ir_watch 22 120 0x06C
 *
 * 用途：把某个 GPIO 当"逻辑探针"用——
 *   用户把该引脚短接到 3V3 或 GND，本工具立刻打印跳变与时间戳，
 *   以此判断 pad 是否可用、mux 偏移是否指对了脚。
 * 只读，不改方向、不改电平。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>
#include <stdint.h>

#define GPIO_BASE(n) (0x0209C000u + (n) / 32 * 0x1000u)
#define IOMUXC_BASE  0x020E0000u
#define MAP_SIZE     0x10000u

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "用法: %s <gpio> <秒数> [mux偏移]\n", argv[0]);
        return 2;
    }
    int gpio = atoi(argv[1]);
    int secs = atoi(argv[2]);
    unsigned mux_off = (argc > 3) ? (unsigned)strtoul(argv[3], NULL, 16) : 0;

    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    unsigned gpio_base = GPIO_BASE(gpio);
    unsigned gpio_pa = gpio_base & ~0xFFFu;
    volatile uint32_t *gp = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE,
                                 MAP_SHARED, fd, gpio_pa);
    volatile uint32_t *im = mmap(NULL, MAP_SIZE, PROT_READ | PROT_WRITE,
                                 MAP_SHARED, fd, IOMUXC_BASE);
    if (gp == MAP_FAILED || im == MAP_FAILED) { perror("mmap"); return 1; }

    int bank = gpio / 32, bit = gpio % 32;
    volatile uint32_t *dr   = (uint32_t *)((char *)gp + 0x00);
    volatile uint32_t *gdir = (uint32_t *)((char *)gp + 0x04);
    volatile uint32_t *psr  = (uint32_t *)((char *)gp + 0x08);

    printf("[ir_watch] gpio%d = GPIO%d_IO%02d  bank%d bit%d\n",
           gpio, bank + 1, bit, bank, bit);
    printf("[ir_watch] mux 0x%03X = 0x%X   conf 0x%03X = 0x%X\n",
           mux_off, mux_off ? im[mux_off / 4] : 0, mux_off + 0x288,
           mux_off ? im[(mux_off + 0x288) / 4] : 0);
    printf("[ir_watch] GDIR=0x%08X (bit%d=%d %s)  DR=0x%08X\n",
           *gdir, bit, (*gdir >> bit) & 1,
           ((*gdir >> bit) & 1) ? "输出" : "输入", *dr);
    printf("[ir_watch] 现在可以把该脚短接 3V3 / GND，监视 %d 秒……\n", secs);
    fflush(stdout);

    long long t0 = now_ms();
    int last = (*psr >> bit) & 1;
    int changes = 0;
    printf("[ir_watch] t=0ms 初始电平=%d\n", last);
    fflush(stdout);

    while (now_ms() - t0 < (long long)secs * 1000) {
        int cur = (*psr >> bit) & 1;
        if (cur != last) {
            printf("[ir_watch] t=%5lldms  电平 %d -> %d\n", now_ms() - t0, last, cur);
            fflush(stdout);
            last = cur;
            changes++;
        }
    }
    printf("[ir_watch] 结束：共 %d 次跳变，末电平=%d\n", changes, last);
    munmap((void *)gp, 0x1000);
    munmap((void *)im, MAP_SIZE);
    close(fd);
    return 0;
}
