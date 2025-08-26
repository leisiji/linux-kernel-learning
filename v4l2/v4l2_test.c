#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/ioctl.h>
#include <unistd.h>

struct arguments_t {
    char *vdev_name;
    uint32_t timeout_ms;
    unsigned int loop_count;
    char *output_dir;
};

int open_video_device(const char *vdevice, struct v4l2_pix_format *pix_fmt, bool *mplane_api)
{
    int fd = open(vdevice, O_RDWR);

    struct v4l2_capability caps;
    memset(&caps, 0, sizeof(caps));
    ioctl(fd, VIDIOC_QUERYCAP, &caps);

    if (caps.capabilities & V4L2_CAP_VIDEO_CAPTURE) {
        printf("Using single-planar API\n");
        *mplane_api = false;
    } else if (caps.capabilities & V4L2_CAP_VIDEO_CAPTURE_MPLANE) {
        printf("Using multi-planar API\n");
        *mplane_api = true;
    }

    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = *mplane_api ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(fd, VIDIOC_G_FMT, &fmt);
    memcpy(pix_fmt, &fmt.fmt.pix, sizeof(*pix_fmt));

    printf("Actual image width:  %u\n", pix_fmt->width);
    printf("Actual image height: %u\n", pix_fmt->height);
    printf("Actual image format: %.4s\n", (char *)&pix_fmt->pixelformat);
    printf("Actual image size:   %u\n", pix_fmt->sizeimage);

    return fd;
}

int main(int argc, char *argv[])
{
    static const unsigned int num_buffers = 4;
    void *buffer_maps[num_buffers];
    unsigned int buffer_lengths[num_buffers];
    struct pollfd pfds[1];
    struct arguments_t args = {
        .vdev_name = "/dev/video0",
        .timeout_ms = 5000,
        .loop_count = 10, // 生成 10 张图
        .output_dir = "/tmp",
    };

    struct v4l2_pix_format pix_fmt;
    bool mplane_api;
    int v4l2_fd = open_video_device(args.vdev_name, &pix_fmt, &mplane_api);

    if (mplane_api) {
        fprintf(stderr, "This example does not support multi-planar API, but device does.\n");
        return 1;
    }

    /* 1. Request buffers from V4L2 device */
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = num_buffers;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP; // Use MMAP instead of DMABUF

    ioctl(v4l2_fd, VIDIOC_REQBUFS, &req);

    /* 2. Query buffer info and mmap */
    for (unsigned int i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;

        ioctl(v4l2_fd, VIDIOC_QUERYBUF, &buf);

        buffer_lengths[i] = buf.length;
        buffer_maps[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, v4l2_fd, buf.m.offset);

        if (buffer_maps[i] == MAP_FAILED) {
            perror("mmap");
            return 1;
        }
    }

    /* 3. Queue all buffers */
    for (unsigned int i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;

        ioctl(v4l2_fd, VIDIOC_QBUF, &buf);
    }

    /* 4. Start streaming */
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(v4l2_fd, VIDIOC_STREAMON, &type);

    pfds[0].fd = v4l2_fd;
    pfds[0].events = POLLIN;
    unsigned int loop_count = 0;
    while (loop_count < args.loop_count) {
        int ret = poll(pfds, 1, args.timeout_ms);
        if (ret == 0) {
            printf("poll timeout\n");
            break;
        }

        if (pfds[0].revents & POLLIN) {
            struct v4l2_buffer buf;
            memset(&buf, 0, sizeof(buf));
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buf.memory = V4L2_MEMORY_MMAP;

            /* 5. Dequeue a buffer */
            if (ioctl(v4l2_fd, VIDIOC_DQBUF, &buf) == -1) {
                perror("VIDIOC_DQBUF");
                break;
            }

            // Process the buffer
            char filename[128];
            snprintf(filename, sizeof(filename), "%s/image_%u.raw", args.output_dir, loop_count);
            FILE *fp = fopen(filename, "w");
            fwrite(buffer_maps[buf.index], buf.bytesused, 1, fp);
            fclose(fp);
            printf("Dumping %u bytes to %s\n", buf.bytesused, filename);

            /* 6. Re-queue the buffer */
            ioctl(v4l2_fd, VIDIOC_QBUF, &buf);
            loop_count++;
        }
    }

    /* 7. Stop streaming */
    ioctl(v4l2_fd, VIDIOC_STREAMOFF, &type);

    for (unsigned int i = 0; i < req.count; i++) {
        munmap(buffer_maps[i], buffer_lengths[i]);
    }
    close(v4l2_fd);

    return 0;
}
