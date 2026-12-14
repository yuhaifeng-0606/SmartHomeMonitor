/*
 * DHT11 温湿度读取（单总线，i.MX6ULL 用户态 bit-bang）
 *   DATA = gpio119 = GPIO4_IO23 (CN3 pin16)
 *
 * 时序（DHT11 数据手册）：
 *   主机拉低 >=18ms -> 释放 -> DHT11 响应 80us 低 + 80us 高
 *   -> 40bit，每 bit = 50us 低 + 高电平(26~28us=0 / 70us=1)
 *   -> 5 字节：湿度整数/湿度小数/温度整数/温度小数/校验和
 *
 * 编译： gcc -O2 -o dht11_test dht11_test.c
 * 运行： ./dht11_test      （两次之间至少间隔 2 秒）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO4_BASE 0x020A8000
#define OFF_DR     0x00
#define OFF_GDIR   0x04
#define OFF_PSR    0x08
#define PIN_DHT    23

static volatile uint32_t *g;

static void set_dir(int p,int o){uint32_t x=g[OFF_GDIR/4];if(o)x|=(1u<<p);else x&=~(1u<<p);g[OFF_GDIR/4]=x;}
static void set_val(int p,int v){uint32_t x=g[OFF_DR/4];if(v)x|=(1u<<p);else x&=~(1u<<p);g[OFF_DR/4]=x;}
static int  get_val(int p){return (g[OFF_PSR/4]>>p)&1;}
static double now_us(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e6+t.tv_nsec/1e3;}

static int wait_level(int lv, double timeout_us, const char*what){
    double t0=now_us();
    while(get_val(PIN_DHT)!=lv){
        if(now_us()-t0>timeout_us){
            printf("  超时: 等%s失败 (当前电平=%d)\n", what, get_val(PIN_DHT));
            return -1;
        }
    }
    return 0;
}

static int dht11_read(uint8_t *d)
{
    memset(d, 0, 5);
    /* 起始信号：拉低 20ms */
    set_dir(PIN_DHT, 1); set_val(PIN_DHT, 0);
    usleep(20000);
    set_val(PIN_DHT, 1);
    set_dir(PIN_DHT, 0);       /* 释放总线 */

    if (wait_level(0, 300, "响应低") < 0) return -1;
    if (wait_level(1, 300, "响应低结束") < 0) return -1;
    if (wait_level(0, 300, "响应高结束") < 0) return -1;

    for (int i = 0; i < 40; i++) {
        if (wait_level(1, 300, "bit上升沿") < 0) return -1;
        double t0 = now_us();
        if (wait_level(0, 300, "bit下降沿") < 0) return -1;
        double w = now_us() - t0;
        if (w > 50) d[i / 8] |= (uint8_t)(1 << (7 - (i % 8)));
    }
    uint8_t sum = (uint8_t)(d[0] + d[1] + d[2] + d[3]);
    return (sum == d[4]) ? 0 : -2;
}

int main(int argc, char **argv)
{
    int max_try = (argc > 1) ? atoi(argv[1]) : 8;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);

    printf("DHT11 read (DATA=gpio119), 最多重试 %d 次\n", max_try);

    for (int t = 1; t <= max_try; t++) {
        uint8_t d[5];
        int rc = dht11_read(d);
        if (rc == 0) {
            printf("  第 %d 次成功: raw=%02X %02X %02X %02X %02X\n",
                   t, d[0], d[1], d[2], d[3], d[4]);
            printf("  => 湿度 %d.%d %%RH   温度 %d.%d C\n", d[0], d[1], d[2], d[3]);
            return 0;
        }
        if (rc == -2) printf("  第 %d 次: 校验失败\n", t);
        usleep(2200000);   /* DHT11 间隔 >=2s */
    }
    printf("  %d 次全部失败\n", max_try);
    return 2;
}
