/*
 * iomux_ir.c —— 定位并修复 UART2_CTS_B（GPIO1_IO22 / CN3 pin19）的 pinmux
 *
 * 背景（18:19 实测）：
 *   /sys/kernel/debug/pinctrl/20e0000.iomuxc/pinmux-pins 里
 *     pin 39 (MX6UL_PAD_UART2_CTS_B): (MUX UNCLAIMED) (GPIO UNCLAIMED)
 *   说明设备树没有任何 iomuxc 组把这个 pad 配成 GPIO，它停留在复位默认
 *   ALT0 = UART2_CTS。于是 GPIO1_PSR bit22 恒读 0，而 HX1838 空闲必须是高，
 *   readIrNec() 第一步 waitLevel(pin,0) 立即满足、第二步等上升沿永远超时，
 *   结果一条码都解不出来，且完全静默。
 *
 * 用法：
 *   ./iomux_ir            只读：扫描 mux 区、自校验偏移假设、打印当前 mux/conf
 *   ./iomux_ir --fix      自校验通过后写 mux=ALT5 + conf=0x10B0，再读一次引脚电平
 *
 * 自校验依据（i.MX6UL IOMUXC 的 pad 寄存器按 pin index 线性排列）：
 *   index 32 = GPIO1_IO09，被 hoggrp 声明为 GPIO → mux 应读 5 (ALT5)
 *   index 33 = UART1_TX_DATA，uart1grp 用 → mux 应读 0 (ALT0)
 *   两条同时成立才认为 mux 地址 = 0x020E0000 + 4*index，否则一个字节都不写。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>

#define IOMUXC_BASE 0x020E0000u
#define GPIO1_BASE  0x0209C000u
#define OFF_GDIR    0x04
#define OFF_PSR     0x08
#define PIN_IR      22

#define IDX_IR      39      /* MX6UL_PAD_UART2_CTS_B */
#define MUX_ALT5    0x5     /* ALT5 = GPIO */
#define CONF_IR     0x10B0  /* HYS + 100K 上拉 + 中速，和其它输入脚一致 */

int main(int argc, char **argv)
{
    int do_fix = (argc > 1 && strcmp(argv[1], "--fix") == 0);
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint32_t *iom = (volatile uint32_t *)mmap(
        NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, IOMUXC_BASE);
    volatile uint32_t *gpio = (volatile uint32_t *)mmap(
        NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO1_BASE);
    if (iom == MAP_FAILED || gpio == MAP_FAILED) { perror("mmap"); return 1; }

    printf("=== mux 区扫描（offset 0x00~0x50，每 4 字节一个 pad index）===\n");
    for (int off = 0x00; off <= 0x50; off += 4)
        printf("  index %2d  mux[0x%03X] = 0x%08X\n", off / 4, off, iom[off / 4]);

    /* --- 自校验：两条已知 pad 的 mux 都对才继续 --- */
    uint32_t m32 = iom[0x80 / 4];   /* index 32  GPIO1_IO09  -> 期望 5 */
    uint32_t m33 = iom[0x84 / 4];   /* index 33  UART1_TX_DATA -> 期望 0 */
    printf("\n=== 偏移假设自校验 ===\n");
    printf("  index32(GPIO1_IO09) = 0x%X  期望 0x5  %s\n", m32, m32 == 0x5 ? "OK" : "NG");
    printf("  index33(UART1_TX)   = 0x%X  期望 0x0  %s\n", m33, m33 == 0x0 ? "OK" : "NG");
    if (m32 != 0x5 || m33 != 0x0) {
        printf("★ 偏移假设不成立，拒绝写入任何寄存器\n");
        return 2;
    }

    printf("\n=== 目标 pad ===\n");
    printf("  index %d (UART2_CTS_B) mux[0x%03X] = 0x%X (期望修复前为 0 = ALT0)\n",
           IDX_IR, IDX_IR * 4, iom[IDX_IR]);
    printf("  conf[0x%03X] = 0x%X\n", 0x2F0 + IDX_IR * 4,
           iom[(0x2F0 + IDX_IR * 4) / 4]);

    /* 先把脚设成输入，再读空闲电平 —— 这一步之前会恒为 0 */
    gpio[OFF_GDIR / 4] &= ~(1u << PIN_IR);
    printf("\n=== 修复前 GPIO1_PSR bit%d = %d（HX1838 空闲应为 1）===\n",
           PIN_IR, (int)((gpio[OFF_PSR / 4] >> PIN_IR) & 1u));

    if (!do_fix) {
        printf("\n只读模式结束。加 --fix 才会写寄存器。\n");
        return 0;
    }

    /* --- 写 mux=ALT5 --- */
    volatile uint32_t *pmux  = &iom[(IDX_IR * 4) / 4];
    volatile uint32_t *pconf = &iom[(0x2F0 + IDX_IR * 4) / 4];
    uint32_t old_mux = *pmux, old_conf = *pconf;
    *pmux  = MUX_ALT5;
    *pconf = CONF_IR;
    __sync_synchronize();
    printf("\n=== 写入 ===\n");
    printf("  mux : 0x%X -> 0x%X  回读 0x%X %s\n", old_mux, MUX_ALT5, *pmux,
           *pmux == MUX_ALT5 ? "OK" : "FAILED");
    printf("  conf: 0x%X -> 0x%X  回读 0x%X %s\n", old_conf, CONF_IR, *pconf,
           *pconf == CONF_IR ? "OK" : "FAILED");

    usleep(50000);
    /* 重新确认方向为输入，再读一次 */
    gpio[OFF_GDIR / 4] &= ~(1u << PIN_IR);
    printf("\n=== 修复后 GPIO1_PSR bit%d = %d ===\n", PIN_IR,
           (int)((gpio[OFF_PSR / 4] >> PIN_IR) & 1u));
    printf("  若为 1：mux 是根因，模块本身没问题；接着用 --irdump 抓码\n");
    printf("  若仍为 0：mux 之外还有硬件问题（模块没供电 / OUT 接错脚 / 线松）\n");

    munmap((void *)iom, 0x1000);
    munmap((void *)gpio, 0x1000);
    close(fd);
    return 0;
}
