/*
 * ESP-01S 串口探测（标准 termios，非阻塞读）
 *   发 "AT\r\n"，收 2 秒，打印原始字节 + 文本
 *   编译： gcc -O2 -o at_probe at_probe.c
 *   运行： ./at_probe [波特率]     默认 115200
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/select.h>

static speed_t get_speed(long b) {
    switch (b) {
        case 9600:   return B9600;
        case 19200:  return B19200;
        case 38400:  return B38400;
        case 57600:  return B57600;
        case 115200: return B115200;
        case 74880:  return B115200;  /* 74880 无此常量，按 115200 近似 */
        default:     return B115200;
    }
}

int main(int argc, char **argv)
{
    long baud = (argc > 1) ? atol(argv[1]) : 115200;
    const char *dev = (argc > 2) ? argv[2] : "/dev/ttymxc1";
    int fd = open(dev, O_RDWR | O_NOCTTY);
    if (fd < 0) { perror(dev); return 1; }

    struct termios tio;
    tcgetattr(fd, &tio);
    cfmakeraw(&tio);
    cfsetispeed(&tio, get_speed(baud));
    cfsetospeed(&tio, get_speed(baud));
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~CRTSCTS;
    tio.c_cc[VMIN]  = 0;
    tio.c_cc[VTIME] = 2;          /* 200ms 超时 */
    tcsetattr(fd, TCSANOW, &tio);
    tcflush(fd, TCIOFLUSH);

    printf("===== AT probe @ %ld on %s =====\n", baud, dev);
    const char *cmd = "AT\r\n";
    printf("发送: AT\\r\\n\n");
    write(fd, cmd, strlen(cmd));
    usleep(200000);

    unsigned char buf[512];
    int total = 0;
    for (int round = 0; round < 10; round++) {   /* 累计约 2 秒 */
        fd_set rf;
        FD_ZERO(&rf); FD_SET(fd, &rf);
        struct timeval tv = {0, 200000};
        int r = select(fd + 1, &rf, NULL, NULL, &tv);
        if (r > 0) {
            int n = read(fd, buf + total, (int)sizeof(buf) - total);
            if (n > 0) total += n;
            if (total >= (int)sizeof(buf)) break;
        }
    }

    printf("收到 %d 字节\n", total);
    if (total > 0) {
        printf("hex: ");
        for (int i = 0; i < total && i < 128; i++) printf("%02X ", buf[i]);
        printf("\n文本: ");
        for (int i = 0; i < total; i++) {
            unsigned char ch = buf[i];
            putchar((ch >= 0x20 && ch < 0x7F) || ch == '\r' || ch == '\n' ? ch : '.');
        }
        printf("\n");
    }
    close(fd);
    return total > 0 ? 0 : 2;
}
