/*
 * ESP-01S 输出探测：不通过 UART，直接用 GPIO 读 ESP 的 TX
 *   ESP-TX 临时接 CN3 pin19 = UART2_CTS = gpio22 = GPIO1_IO22
 *
 * 同时从 UART2_TX 发 AT，若 ESP 有响应会在 TX 线上产生电平跳变。
 * 跳变 > 0  -> ESP 在工作，只是 UART2_RX 通道有问题
 * 跳变 = 0  -> ESP 没启动（供电/EN/模块）
 *
 * 编译： gcc -O2 -o at_probe_gpio at_probe_gpio.c
 * 运行： ./at_probe_gpio
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <termios.h>
#include <sys/mman.h>

#define GPIO1_BASE 0x0209C000
#define OFF_GDIR   0x04
#define OFF_PSR    0x08
#define PIN_ESP_TX 22

static volatile uint32_t *g;

static double now_us(void){
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1e6 + t.tv_nsec/1e3;
}

int main(int argc, char **argv)
{
    int rounds = (argc > 1) ? atoi(argv[1]) : 6;
    int fd = open("/dev/mem", O_RDWR|O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO1_BASE);

    /* gpio22 设为输入 */
    g[OFF_GDIR/4] &= ~(1u << PIN_ESP_TX);

    const char *dev = (argc > 2) ? argv[2] : "/dev/ttymxc1";
    int sp = open(dev, O_RDWR | O_NOCTTY);
    if (sp >= 0) {
        struct termios tio; tcgetattr(sp, &tio); cfmakeraw(&tio);
        cfsetispeed(&tio, B115200); cfsetospeed(&tio, B115200);
        tio.c_cflag |= (CLOCAL|CREAD); tio.c_cflag &= ~CRTSCTS;
        tio.c_cc[VMIN]=0; tio.c_cc[VTIME]=0;
        tcsetattr(sp, TCSANOW, &tio); tcflush(sp, TCIOFLUSH);
    }

    printf("AT probe (GPIO 直读 ESP TX, gpio22), %d 轮 x 500ms\n", rounds);

    int total = 0;
    for (int round = 0; round < rounds; round++) {
        if (sp >= 0) write(sp, "AT\r\n", 4);

        int cnt = 0;
        int last = (g[OFF_PSR/4] >> PIN_ESP_TX) & 1;
        double t0 = now_us();
        while (now_us() - t0 < 500000.0) {         /* 500ms 窗口 */
            int v = (g[OFF_PSR/4] >> PIN_ESP_TX) & 1;
            if (v != last) { cnt++; last = v; }
        }
        total += cnt;
        printf("  第 %d 次: 跳变 %d 次（当前电平 %d）\n", round+1, cnt, last);
        fflush(stdout);
    }

    printf("\n合计跳变 %d 次\n", total);
    if (total > 0)
        printf("判定: ESP 有输出 -> UART2_RX 通道（pin23 或 mux）有问题\n");
    else
        printf("判定: ESP 完全无输出 -> 供电 / EN / 模块损坏\n");
    return total > 0 ? 0 : 2;
}
