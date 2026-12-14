/*
 * TM1637 四位数码管测试（i.MX6ULL 用户态 bit-bang）
 *   CLK = gpio133 = GPIO5_IO05 (CN4 pin21)
 *   DIO = gpio132 = GPIO5_IO04 (CN4 pin20)
 *
 * 注：原计划的 CLK 脚 gpio114(CSI_PIXCLK/CN3 p20) 实测被板载下拉，
 *     读到恒低，改用 gpio133。两个脚同在 GPIO5，一块 mmap 搞定。
 *
 * TM1637 协议（类 I2C）：
 *   START: CLK 高时 DIO 下降
 *   数据：LSB first，CLK 低时改变 DIO，CLK 高时采样
 *   ACK:  第 8 个时钟后拉低 DIO
 *   STOP:  CLK 高时 DIO 上升
 *   命令：0x40 写显存自动地址 / 0xC0 起始地址 / 0x88|亮度 显示控制
 *
 * 编译： gcc -O2 -o tm1637_test tm1637_test.c
 * 运行： ./tm1637_test
 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO5_BASE 0x020AC000
#define OFF_DR     0x00
#define OFF_GDIR   0x04
#define OFF_PSR    0x08
#define PIN_DIO    4
#define PIN_CLK    5

static volatile uint32_t *g;

static void dly(int us) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do { clock_gettime(CLOCK_MONOTONIC, &b); }
    while ((b.tv_sec-a.tv_sec)*1000000LL + (b.tv_nsec-a.tv_nsec)/1000 < us);
}
static void set_dir(int p,int o){uint32_t x=g[OFF_GDIR/4];if(o)x|=(1u<<p);else x&=~(1u<<p);g[OFF_GDIR/4]=x;}
static void set_val(int p,int v){uint32_t x=g[OFF_DR/4];if(v)x|=(1u<<p);else x&=~(1u<<p);g[OFF_DR/4]=x;}
static int  get_val(int p){return (g[OFF_PSR/4]>>p)&1;}

static void clk(int v){ set_dir(PIN_CLK,1); set_val(PIN_CLK,v); }
static void dio(int v){ set_dir(PIN_DIO,1); set_val(PIN_DIO,v); }
static void dio_in(void){ set_dir(PIN_DIO,0); }

static void tm_start(void){ clk(1); dio(1); dly(2); dio(0); dly(2); }
static void tm_stop(void) { clk(0); dly(2); dio(0); dly(2); clk(1); dly(2); dio(1); dly(2); }

static int tm_write(uint8_t b)
{
    for (int i = 0; i < 8; i++) {
        clk(0); dly(1);
        dio(b & 1); dly(1);
        clk(1); dly(3);
        b >>= 1;
    }
    clk(0); dly(1);
    dio_in(); dly(2);
    clk(1); dly(3);
    int ack = get_val(PIN_DIO);
    clk(0); dly(1);
    return ack;
}

/* 共阴 7 段码 0~9 */
static const uint8_t SEG[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};

static void tm_show(const int *d, int bright)
{
    tm_start(); tm_write(0x40); tm_stop();          /* 写显存，自动地址递增 */
    tm_start(); tm_write(0xC0);                     /* 从第 1 位开始 */
    for (int i = 0; i < 4; i++) tm_write(SEG[d[i] % 10]);
    tm_stop();
    tm_start(); tm_write((uint8_t)(0x88 | (bright & 7))); tm_stop();   /* 开显示 */
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO5_BASE);

    clk(1); dio(1); dly(10);

    printf("TM1637 test: CLK=gpio133(CN4 p21)  DIO=gpio132(CN4 p20)\n");

    const char *labels[3] = {"1234", "8888", "0000"};
    int seqs[3][4] = {{1,2,3,4},{8,8,8,8},{0,0,0,0}};

    for (int k = 0; k < 3; k++) {
        printf("  -> 显示 %s（2 秒）\n", labels[k]);
        fflush(stdout);
        tm_show(seqs[k], 7);
        sleep(2);
    }
    /* 最后显示 1234 */
    tm_show(seqs[0], 7);
    printf("完成，当前显示 1234\n");
    return 0;
}
