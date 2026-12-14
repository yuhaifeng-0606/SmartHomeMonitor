/* V4L2 采集一帧存 JPEG（验证摄像头链路） */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

static int xioctl(int fd, int req, void *arg) {
    int r;
    do { r = ioctl(fd, req, arg); } while (r == -1 && errno == EINTR);
    return r;
}

int main(int argc, char **argv) {
    const char *dev = argc > 1 ? argv[1] : "/dev/video0";
    const char *out = argc > 2 ? argv[2] : "/tmp/frame.jpg";
    int fd = open(dev, O_RDWR | O_NONBLOCK);
    if (fd < 0) { perror("open"); return 1; }

    // 1. 查询能力
    struct v4l2_capability cap;
    if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) { perror("QUERYCAP"); return 1; }
    printf("设备: %s 驱动: %s 能力: 0x%X\n", cap.card, cap.driver, cap.capabilities);

    // 2. 设 MJPG 640x480
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = 640;
    fmt.fmt.pix.height = 480;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
        perror("S_FMT MJPG");
        // 回退 YUYV
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
        if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) { perror("S_FMT YUYV"); return 1; }
    }
    printf("格式: %c%c%c%c %ux%u 每帧 %u 字节\n",
        (fmt.fmt.pix.pixelformat>>0)&0xFF, (fmt.fmt.pix.pixelformat>>8)&0xFF,
        (fmt.fmt.pix.pixelformat>>16)&0xFF, (fmt.fmt.pix.pixelformat>>24)&0xFF,
        fmt.fmt.pix.width, fmt.fmt.pix.height, fmt.fmt.pix.sizeimage);

    // 3. 申请缓冲
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 4; req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0) { perror("REQBUFS"); return 1; }

    struct { void *start; size_t len; } bufs[4];
    for (int i = 0; i < (int)req.count; i++) {
        struct v4l2_buffer b; memset(&b, 0, sizeof(b));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return 1; }
        bufs[i].len = b.length;
        bufs[i].start = mmap(NULL, b.length, PROT_READ|PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        if (bufs[i].start == MAP_FAILED) { perror("mmap"); return 1; }
    }

    // 4. 入队 + 流开启
    for (int i = 0; i < (int)req.count; i++) {
        struct v4l2_buffer b; memset(&b, 0, sizeof(b));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (xioctl(fd, VIDIOC_QBUF, &b) < 0) { perror("QBUF"); return 1; }
    }
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return 1; }

    // 5. 等一帧
    fd_set fds; FD_ZERO(&fds); FD_SET(fd, &fds);
    struct timeval tv = {3, 0};
    int r = select(fd+1, &fds, NULL, NULL, &tv);
    if (r <= 0) { printf("超时：3 秒内无帧\n"); return 2; }
    struct v4l2_buffer b; memset(&b, 0, sizeof(b));
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) { perror("DQBUF"); return 1; }
    printf("抓到一帧：%u 字节\n", b.bytesused);

    // 6. 存文件
    FILE *fp = fopen(out, "wb");
    fwrite(bufs[b.index].start, 1, b.bytesused, fp);
    fclose(fp);
    printf("已存: %s\n", out);

    xioctl(fd, VIDIOC_STREAMOFF, &type);
    close(fd);
    return 0;
}
