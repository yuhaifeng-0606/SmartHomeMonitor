// iomux_probe.c —— 直接 mmap IOMUXC，验证寄存器可写性并设置 ALT5(GPIO)
// 用法： ./iomux_probe                只读，打印 0x028 / 0x318
//        ./iomux_probe set 0x28 5     写 mux
//        ./iomux_probe set 0x318 0x59 写 conf
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>

#define IOMUXC_BASE 0x020E0000u

int main(int argc, char** argv)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint32_t* base = (volatile uint32_t*)mmap(
        NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, IOMUXC_BASE);
    if (base == MAP_FAILED) { perror("mmap"); close(fd); return 1; }

    if (argc >= 4 && strcmp(argv[1], "set") == 0) {
        uint32_t off = (uint32_t)strtoul(argv[2], NULL, 0);
        uint32_t val = (uint32_t)strtoul(argv[3], NULL, 0);
        volatile uint32_t* p = (volatile uint32_t*)((char*)base + off);
        uint32_t before = *p;
        *p = val;
        __sync_synchronize();
        uint32_t after = *p;
        printf("off=0x%03X  before=0x%08X  wrote=0x%08X  readback=0x%08X  %s\n",
               off, before, val, after, (after == val) ? "OK" : "FAILED(写入未生效)");
        munmap((void*)base, 0x1000);
        close(fd);
        return (after == val) ? 0 : 2;
    }

    printf("mux  0x028 = 0x%08X  (期望 0x5 = ALT5 GPIO1_IO18)\n", base[0x028 / 4]);
    printf("conf 0x318 = 0x%08X  (期望 0x59)\n", base[0x318 / 4]);
    munmap((void*)base, 0x1000);
    close(fd);
    return 0;
}
