/*
 * ADS1115 四通道采样（软件 I2C）
 *   A0 = MQ-2 烟雾（经 10K+10K 分压）
 *   A1 = 火焰 HW-484
 *   A2 = 雨滴 MH-RD
 *   A3 = 光敏
 *
 * PGA = ±4.096V，LSB = 4.096/32768 = 0.000125 V
 * 编译： gcc -O2 -o ads1115_4ch ads1115_4ch.c
 * 用法： ./ads1115_4ch [次数]    默认 3 轮
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>

#define GPIO4_BASE 0x020A8000
#define OFF_DR   0x00
#define OFF_GDIR 0x04
#define OFF_PSR  0x08
#define PIN_SCL  21
#define PIN_SDA  22
#define ADS_ADDR 0x48
#define LSB      0.000125

static volatile uint32_t *g;

static void dly_us(int us) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do { clock_gettime(CLOCK_MONOTONIC, &b); }
    while ((b.tv_sec-a.tv_sec)*1000000LL + (b.tv_nsec-a.tv_nsec)/1000 < us);
}
static void set_dir(int p,int o){uint32_t x=g[OFF_GDIR/4];if(o)x|=(1u<<p);else x&=~(1u<<p);g[OFF_GDIR/4]=x;}
static void set_val(int p,int v){uint32_t x=g[OFF_DR/4];if(v)x|=(1u<<p);else x&=~(1u<<p);g[OFF_DR/4]=x;}
static int  get_val(int p){return (g[OFF_PSR/4]>>p)&1;}
static void scl(int v){set_dir(PIN_SCL,1);set_val(PIN_SCL,v);}
static void sda(int v){set_dir(PIN_SDA,1);set_val(PIN_SDA,v);}
static void sda_in(void){set_dir(PIN_SDA,0);}
static void i2c_start(void){sda(1);scl(1);dly_us(5);sda(0);dly_us(5);scl(0);dly_us(5);}
static void i2c_stop(void){sda(0);scl(1);dly_us(5);sda(1);dly_us(5);}
static int i2c_write(uint8_t b){
    for(int i=0;i<8;i++){sda((b&0x80)?1:0);b<<=1;dly_us(2);scl(1);dly_us(5);scl(0);dly_us(2);}
    sda_in();dly_us(2);scl(1);dly_us(5);
    int nack=get_val(PIN_SDA);
    scl(0);dly_us(2);
    return nack;
}
static uint8_t i2c_read(uint8_t ack){
    uint8_t b=0;
    sda_in();
    for(int i=0;i<8;i++){dly_us(2);scl(1);dly_us(5);b=(uint8_t)((b<<1)|get_val(PIN_SDA));scl(0);dly_us(2);}
    sda(ack?0:1);dly_us(2);scl(1);dly_us(5);scl(0);dly_us(2);
    sda_in();
    return b;
}
static int ads_write(uint8_t reg,uint16_t v){
    i2c_start();
    if(i2c_write(ADS_ADDR<<1)){i2c_stop();return -1;}
    if(i2c_write(reg)){i2c_stop();return -1;}
    if(i2c_write(v>>8)){i2c_stop();return -1;}
    if(i2c_write(v&0xFF)){i2c_stop();return -1;}
    i2c_stop();
    return 0;
}
static int ads_read(uint8_t reg,uint16_t*out){
    i2c_start();
    if(i2c_write(ADS_ADDR<<1)){i2c_stop();return -1;}
    if(i2c_write(reg)){i2c_stop();return -1;}
    i2c_start();
    if(i2c_write((ADS_ADDR<<1)|1)){i2c_stop();return -1;}
    uint8_t hi=i2c_read(1), lo=i2c_read(0);
    i2c_stop();
    *out=(uint16_t)((hi<<8)|lo);
    return 0;
}
/*
 * ch: 0..3，对应 MUX = 100/101/110/111（AINx 对 GND 单端）
 *   ★ ADS1115 的 MUX 编码：000~011 是差分，100~111 才是单端对 GND
 *     000 = AIN0-AIN1, 001 = AIN0-AIN3, 010 = AIN1-AIN3, 011 = AIN2-AIN3
 *     100 = AIN0-GND, 101 = AIN1-GND, 110 = AIN2-GND, 111 = AIN3-GND
 *   用错编码会读到通道间的差分电压（可能出现负值）。
 */
static int read_ch(int ch, uint16_t *out){
    uint16_t cfg = 0x8000 | ((uint16_t)(ch + 4)<<12) | (1<<9) | (1<<8) | (4<<5) | 3;
    if (ads_write(0x01, cfg) != 0) return -1;
    dly_us(15000);
    return ads_read(0x00, out);
}

int main(int argc, char **argv)
{
    int rounds = (argc > 1) ? atoi(argv[1]) : 3;
    int fd = open("/dev/mem", O_RDWR|O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);
    sda(1); scl(1); dly_us(20);

    printf("%-5s %-16s %-16s %-16s %-16s\n", "轮次", "A0 MQ-2", "A1 火焰", "A2 雨滴", "A3 光敏");
    for (int r = 1; r <= rounds; r++) {
        uint16_t v[4] = {0,0,0,0};
        int ok = 1;
        for (int c = 0; c < 4; c++)
            if (read_ch(c, &v[c]) != 0) { ok = 0; break; }
        if (!ok) { printf("%-5d 读取失败\n", r); continue; }
        printf("%-5d %-16s %-16s %-16s %-16s\n", r,
            ({ static char b0[32]; snprintf(b0,sizeof b0,"%d/%.3fV",(int16_t)v[0],(int16_t)v[0]*LSB); b0; }),
            ({ static char b1[32]; snprintf(b1,sizeof b1,"%d/%.3fV",(int16_t)v[1],(int16_t)v[1]*LSB); b1; }),
            ({ static char b2[32]; snprintf(b2,sizeof b2,"%d/%.3fV",(int16_t)v[2],(int16_t)v[2]*LSB); b2; }),
            ({ static char b3[32]; snprintf(b3,sizeof b3,"%d/%.3fV",(int16_t)v[3],(int16_t)v[3]*LSB); b3; }));
        usleep(200000);
    }
    return 0;
}
