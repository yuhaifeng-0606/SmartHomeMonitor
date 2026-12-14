/*
 * SSD1306 0.96" OLED 测试（i.MX6ULL 软件 I2C）
 *   SCL = gpio117 = GPIO4_IO21 (CN3 p29)
 *   SDA = gpio118 = GPIO4_IO22 (CN3 p31)
 *   地址 0x3C
 *
 * 测试序列：全屏点亮 -> 棋盘格 -> 清屏 -> 边框
 *
 * 编译： gcc -O2 -o ssd1306_test ssd1306_test.c
 * 运行： ./ssd1306_test
 */
#include <stdio.h>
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
#define PIN_SCL    21
#define PIN_SDA    22
#define OLED_ADDR  0x3C
#define WIDTH      128
#define PAGES      8

static volatile uint32_t *g;

static void dly(int us){struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);
    do{clock_gettime(CLOCK_MONOTONIC,&b);}while((b.tv_sec-a.tv_sec)*1000000LL+(b.tv_nsec-a.tv_nsec)/1000<us);}
static void set_dir(int p,int o){uint32_t x=g[OFF_GDIR/4];if(o)x|=(1u<<p);else x&=~(1u<<p);g[OFF_GDIR/4]=x;}
static void set_val(int p,int v){uint32_t x=g[OFF_DR/4];if(v)x|=(1u<<p);else x&=~(1u<<p);g[OFF_DR/4]=x;}
static void scl(int v){set_dir(PIN_SCL,1);set_val(PIN_SCL,v);}
static void sda(int v){set_dir(PIN_SDA,1);set_val(PIN_SDA,v);}
static void sda_in(void){set_dir(PIN_SDA,0);}
static int get_val(int p){return (g[OFF_PSR/4]>>p)&1;}

static void i2c_start(void){sda(1);scl(1);dly(4);sda(0);dly(4);scl(0);dly(4);}
static void i2c_stop(void){sda(0);scl(1);dly(4);sda(1);dly(4);}
static int i2c_write(uint8_t b){
    for(int i=0;i<8;i++){sda((b&0x80)?1:0);b<<=1;dly(2);scl(1);dly(4);scl(0);dly(2);}
    sda_in();dly(2);scl(1);dly(4);
    int nack=get_val(PIN_SDA);
    scl(0);dly(2);
    return nack;
}

static void ssd_cmd(uint8_t c){
    i2c_start(); i2c_write(OLED_ADDR<<1); i2c_write(0x00); i2c_write(c); i2c_stop();
}
static void ssd_cmds(const uint8_t *p, int n){
    i2c_start(); i2c_write(OLED_ADDR<<1); i2c_write(0x00);
    for(int i=0;i<n;i++) i2c_write(p[i]);
    i2c_stop();
}
static void ssd_data(const uint8_t *buf, int n){
    i2c_start(); i2c_write(OLED_ADDR<<1); i2c_write(0x40);
    for(int i=0;i<n;i++) i2c_write(buf[i]);
    i2c_stop();
}

static int ssd_init(void)
{
    static const uint8_t init_seq[] = {
        0xAE, 0xD5,0x80, 0xA8,0x3F, 0xD3,0x00, 0x40,
        0x8D,0x14, 0x20,0x00, 0xA1, 0xC8, 0xDA,0x12,
        0x81,0xCF, 0xD9,0xF1, 0xDB,0x40, 0xA4, 0xA6, 0xAF
    };
    /* 探测：写一个命令看有没有 ACK */
    i2c_start();
    int nack = i2c_write(OLED_ADDR<<1);
    i2c_write(0x00);
    i2c_write(0xAE);
    i2c_stop();
    if (nack) return -1;
    ssd_cmds(init_seq, sizeof(init_seq));
    return 0;
}

/* 设置写入窗口：页 0..7，列 0..127（水平寻址） */
static void ssd_full_window(void)
{
    ssd_cmd(0x21); ssd_cmd(0x00); ssd_cmd(0x7F);   /* 列 0~127 */
    ssd_cmd(0x22); ssd_cmd(0x00); ssd_cmd(0x07);   /* 页 0~7 */
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR|O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }
    g = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, GPIO4_BASE);
    sda(1); scl(1); dly(20);

    printf("SSD1306 test: SCL=gpio117  SDA=gpio118  addr=0x%02X\n", OLED_ADDR);

    if (ssd_init() != 0) { printf("  初始化失败：0x3C 无 ACK\n"); return 2; }
    printf("  初始化 OK\n");

    static uint8_t buf[WIDTH];

    printf("  1) 全屏点亮\n"); fflush(stdout);
    memset(buf, 0xFF, sizeof buf);
    ssd_full_window();
    for (int p = 0; p < PAGES; p++) ssd_data(buf, WIDTH);
    sleep(2);

    printf("  2) 棋盘格\n"); fflush(stdout);
    ssd_full_window();
    for (int p = 0; p < PAGES; p++) {
        for (int x = 0; x < WIDTH; x++)
            buf[x] = ((x / 8 + p) % 2) ? 0xFF : 0x00;
        ssd_data(buf, WIDTH);
    }
    sleep(2);

    printf("  3) 清屏 + 画边框\n"); fflush(stdout);
    memset(buf, 0x00, sizeof buf);
    ssd_full_window();
    for (int p = 0; p < PAGES; p++) ssd_data(buf, WIDTH);

    ssd_full_window();
    /* 画矩形边框：第 0 页顶部 1 像素、第 7 页底部 1 像素、左右各 1 列 */
    for (int p = 0; p < PAGES; p++) {
        for (int x = 0; x < WIDTH; x++) {
            uint8_t v = 0;
            if (p == 0) v |= 0x01;               /* 顶边（bit0 是顶部像素） */
            if (p == PAGES-1) v |= 0x80;         /* 底边 */
            if (x == 0 || x == WIDTH-1) v = 0xFF;/* 左右竖边 */
            buf[x] = v;
        }
        ssd_data(buf, WIDTH);
    }
    printf("  完成（屏幕应显示一个矩形边框）\n");
    return 0;
}
