/* 读 I2C1(0x1a, WM8960) 看总线是否有响应 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>

int main(void)
{
    int fd = open("/dev/i2c-1", O_RDWR);
    if (fd < 0) { perror("open /dev/i2c-1"); return 1; }

    /* 用 I2C_RDWR 读寄存器 0x00（WM8960 的 ID 寄存器） */
    unsigned char reg = 0x00;
    unsigned char val[2] = {0};
    struct i2c_msg msgs[2] = {
        { .addr = 0x1a, .flags = 0, .len = 1, .buf = &reg },
        { .addr = 0x1a, .flags = I2C_M_RD, .len = 2, .buf = val },
    };
    struct i2c_rdwr_ioctl_data io = { .msgs = msgs, .nmsgs = 2 };

    printf("读 WM8960(0x1a) 寄存器 0x00 ...\n");
    if (ioctl(fd, I2C_RDWR, &io) < 0) {
        perror("I2C_RDWR 失败");
        printf("=> WM8960 在 I2C1 上无响应（总线/供电/芯片问题）\n");
        close(fd);
        return 2;
    }
    unsigned short v = ((unsigned short)val[0] << 8) | val[1];
    printf("  返回值 = 0x%04X\n", v);
    printf("=> I2C1 通信正常\n");
    close(fd);
    return 0;
}
