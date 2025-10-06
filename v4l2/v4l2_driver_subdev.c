#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <media/media-device.h>
#include <media/media-entity.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fh.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-subdev.h>
#include <media/videobuf2-vmalloc.h>

#define DRV_NAME       "v4l2_simple_driver"
#define VIDEO_NAME     "Simple V4L2 Device"
#define PIXEL_FORMAT   V4L2_PIX_FMT_RGB24
#define DEFAULT_WIDTH  640
#define DEFAULT_HEIGHT 480

/* 输入源定义 */
#define MAX_INPUTS 1

struct simple_buffer {
    struct vb2_v4l2_buffer vb;
    struct list_head list;
};

struct simple_device {
    struct v4l2_device v4l2_dev;
    struct video_device vdev;
    struct v4l2_pix_format format;
    struct vb2_queue vb_queue;
    struct mutex lock;
    struct list_head buffers;
    atomic_t sequence;

    /* 输入选择相关 */
    int input_index;

    /* 帧生成相关 */
    struct timer_list frame_timer;
    unsigned long frame_interval;
    spinlock_t irqlock;

    /* Media controller 相关 */
    struct media_device mdev;
    struct media_pad video_pad;
    struct v4l2_subdev subdev;
    struct media_pad subdev_pads[2]; /* 一个输入pad，一个输出pad */
};

static struct simple_device *simple_dev;

/* 输入源描述 */
static const struct v4l2_input simple_inputs[MAX_INPUTS] = {{
    .index = 0,
    .name = "Primary Camera",
    .type = V4L2_INPUT_TYPE_CAMERA,
    .status = 0,
}};

/* 子设备操作函数 */
static int simple_subdev_s_stream(struct v4l2_subdev *sd, int enable)
{
    struct simple_device *dev = container_of(sd, struct simple_device, subdev);

    if (enable) {
        // 启动流
        dev->frame_interval = 33;  // 30fps
        mod_timer(&dev->frame_timer, jiffies + msecs_to_jiffies(dev->frame_interval));
        pr_info("Subdevice stream started\n");
    } else {
        // 停止流
        timer_delete_sync(&dev->frame_timer);
        pr_info("Subdevice stream stopped\n");
    }

    return 0;
}

static int simple_subdev_set_format(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
                                    struct v4l2_subdev_format *format)
{
    struct simple_device *dev = container_of(sd, struct simple_device, subdev);

    if (format->pad != 0)  // 只处理输出pad
        return -EINVAL;

    // 设置格式
    format->format.width = clamp(format->format.width, 80U, 1920U);
    format->format.height = clamp(format->format.height, 60U, 1080U);
    format->format.code = MEDIA_BUS_FMT_RGB888_1X24;
    format->format.field = V4L2_FIELD_NONE;
    format->format.colorspace = V4L2_COLORSPACE_SRGB;

    // 更新设备格式
    dev->format.width = format->format.width;
    dev->format.height = format->format.height;
    dev->format.bytesperline = format->format.width * 3;
    dev->format.sizeimage = dev->format.bytesperline * dev->format.height;

    return 0;
}

static int simple_subdev_get_format(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
                                    struct v4l2_subdev_format *format)
{
    struct simple_device *dev = container_of(sd, struct simple_device, subdev);

    if (format->pad != 0)  // 只处理输出pad
        return -EINVAL;

    // 获取当前格式
    format->format.width = dev->format.width;
    format->format.height = dev->format.height;
    format->format.code = MEDIA_BUS_FMT_RGB888_1X24;
    format->format.field = V4L2_FIELD_NONE;
    format->format.colorspace = V4L2_COLORSPACE_SRGB;

    return 0;
}

static const struct v4l2_subdev_video_ops simple_subdev_video_ops = {
    .s_stream = simple_subdev_s_stream,
};

static const struct v4l2_subdev_pad_ops simple_subdev_pad_ops = {
    .set_fmt = simple_subdev_set_format,
    .get_fmt = simple_subdev_get_format,
};

static const struct v4l2_subdev_ops simple_subdev_ops = {
    .video = &simple_subdev_video_ops,
    .pad = &simple_subdev_pad_ops,
};

/* 生成彩色渐变图像 */
static void generate_colorbar(struct simple_buffer *buf, struct v4l2_pix_format *fmt)
{
    int x, y;
    u8 *p = vb2_plane_vaddr(&buf->vb.vb2_buf, 0);
    int stride = fmt->bytesperline;

    for (y = 0; y < fmt->height; y++) {
        for (x = 0; x < fmt->width; x++) {
            int r = (x * 255) / fmt->width;
            int g = (y * 255) / fmt->height;
            int b = 128;

            p[y * stride + x * 3 + 0] = r;  // R
            p[y * stride + x * 3 + 1] = g;  // G
            p[y * stride + x * 3 + 2] = b;  // B
        }
    }
}

/* 帧生成函数 */
static void generate_frame(struct simple_device *dev)
{
    struct simple_buffer *buf;
    unsigned long flags;

    spin_lock_irqsave(&dev->irqlock, flags);

    if (list_empty(&dev->buffers)) {
        spin_unlock_irqrestore(&dev->irqlock, flags);
        return;
    }

    // 获取第一个缓冲区
    buf = list_first_entry(&dev->buffers, struct simple_buffer, list);
    list_del(&buf->list);

    spin_unlock_irqrestore(&dev->irqlock, flags);

    // 生成彩色渐变图像
    generate_colorbar(buf, &dev->format);

    // 填充缓冲区元数据
    buf->vb.vb2_buf.timestamp = ktime_get_ns();
    buf->vb.sequence = atomic_inc_return(&dev->sequence);
    buf->vb.field = V4L2_FIELD_NONE;
    vb2_set_plane_payload(&buf->vb.vb2_buf, 0, dev->format.sizeimage);

    // 标记缓冲区准备就绪
    vb2_buffer_done(&buf->vb.vb2_buf, VB2_BUF_STATE_DONE);
}

/* 定时器回调函数 */
static void frame_timer_callback(struct timer_list *t)
{
    struct simple_device *dev = timer_container_of(dev, t, frame_timer);

    if (vb2_is_streaming(&dev->vb_queue)) {
        generate_frame(dev);
        mod_timer(&dev->frame_timer, jiffies + msecs_to_jiffies(dev->frame_interval));
    }
}

/* vb2队列操作 */
static int queue_setup(struct vb2_queue *vq, unsigned int *num_buffers, unsigned int *num_planes,
                       unsigned int sizes[], struct device *alloc_devs[])
{
    struct simple_device *dev = vb2_get_drv_priv(vq);

    if (*num_planes)
        return sizes[0] < dev->format.sizeimage ? -EINVAL : 0;

    *num_planes = 1;
    sizes[0] = dev->format.sizeimage;
    return 0;
}

static void buffer_queue(struct vb2_buffer *vb)
{
    struct simple_device *dev = vb2_get_drv_priv(vb->vb2_queue);
    struct simple_buffer *buf = container_of(vb, struct simple_buffer, vb.vb2_buf);

    spin_lock_irq(&dev->irqlock);
    list_add_tail(&buf->list, &dev->buffers);
    spin_unlock_irq(&dev->irqlock);
}

static int start_streaming(struct vb2_queue *vq, unsigned int count)
{
    struct simple_device *dev = vb2_get_drv_priv(vq);

    // 重置帧序列号
    atomic_set(&dev->sequence, 0);

    return 0;
}

static void stop_streaming(struct vb2_queue *vq)
{
    struct simple_device *dev = vb2_get_drv_priv(vq);
    struct simple_buffer *buf, *tmp;

    // 停止定时器
    timer_delete_sync(&dev->frame_timer);

    spin_lock_irq(&dev->irqlock);

    // 清空所有缓冲区
    list_for_each_entry_safe(buf, tmp, &dev->buffers, list)
    {
        list_del(&buf->list);
        vb2_buffer_done(&buf->vb.vb2_buf, VB2_BUF_STATE_ERROR);
    }

    spin_unlock_irq(&dev->irqlock);
}

static const struct vb2_ops vb2_ops = {
    .queue_setup = queue_setup,
    .buf_queue = buffer_queue,
    .start_streaming = start_streaming,
    .stop_streaming = stop_streaming,
    .wait_prepare = vb2_ops_wait_prepare,
    .wait_finish = vb2_ops_wait_finish,
};

/* V4L2文件操作 */
static int v4l2_simple_open(struct file *file)
{
    struct simple_device *dev = simple_dev;

    file->private_data = dev;

    if (v4l2_fh_open(file)) {
        return -EBUSY;
    }
    return 0;
}

static int simple_release(struct file *file)
{
    struct simple_device *dev = video_drvdata(file);

    vb2_queue_release(&dev->vb_queue);
    v4l2_fh_release(file);
    return 0;
}

static ssize_t simple_read(struct file *file, char __user *data, size_t count, loff_t *ppos)
{
    struct simple_device *dev = video_drvdata(file);
    return vb2_read(&dev->vb_queue, data, count, ppos, file->f_flags & O_NONBLOCK);
}

static const struct v4l2_file_operations simple_fops = {
    .owner = THIS_MODULE,
    .open = v4l2_simple_open,
    .release = simple_release,
    .read = simple_read,
    .poll = vb2_fop_poll,
    .mmap = vb2_fop_mmap,
    .unlocked_ioctl = video_ioctl2,
};

/* V4L2 ioctl处理 */
static int simple_querycap(struct file *file, void *fh, struct v4l2_capability *cap)
{
    struct simple_device *sdev = video_drvdata(file);

    strscpy(cap->driver, DRV_NAME, sizeof(cap->driver));
    strscpy(cap->card, VIDEO_NAME, sizeof(cap->card));
    snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s", dev_name(sdev->v4l2_dev.dev));

    cap->capabilities =
        V4L2_CAP_DEVICE_CAPS | V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING | V4L2_CAP_READWRITE;

    return 0;
}

static int simple_enum_fmt(struct file *file, void *fh, struct v4l2_fmtdesc *f)
{
    if (f->index != 0)
        return -EINVAL;

    f->pixelformat = PIXEL_FORMAT;
    strscpy(f->description, "RGB24", sizeof(f->description));
    return 0;
}

static int simple_g_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
    struct simple_device *dev = video_drvdata(file);

    fmt->fmt.pix = dev->format;
    return 0;
}

static int simple_s_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
    struct simple_device *dev = video_drvdata(file);
    struct v4l2_pix_format *pix = &fmt->fmt.pix;

    if (vb2_is_busy(&dev->vb_queue))
        return -EBUSY;

    if (pix->pixelformat != PIXEL_FORMAT)
        pix->pixelformat = PIXEL_FORMAT;

    pix->width = clamp(pix->width, 80U, 1920U);
    pix->height = clamp(pix->height, 60U, 1080U);

    pix->bytesperline = pix->width * 3;
    pix->sizeimage = pix->bytesperline * pix->height;
    pix->field = V4L2_FIELD_NONE;
    pix->colorspace = V4L2_COLORSPACE_SRGB;

    dev->format = *pix;
    return 0;
}

/* 输入选择相关操作 */
static int simple_enum_input(struct file *file, void *fh, struct v4l2_input *inp)
{
    if (inp->index >= MAX_INPUTS)
        return -EINVAL;
    *inp = simple_inputs[inp->index];
    return 0;
}

static int simple_g_input(struct file *file, void *fh, unsigned int *i)
{
    struct simple_device *dev = video_drvdata(file);
    *i = dev->input_index;
    return 0;
}

static int simple_s_input(struct file *file, void *fh, unsigned int i)
{
    struct simple_device *dev = video_drvdata(file);

    if (i >= MAX_INPUTS)
        return -EINVAL;

    dev->input_index = i;
    return 0;
}

static const struct v4l2_ioctl_ops simple_ioctl_ops = {
    .vidioc_querycap = simple_querycap,
    .vidioc_enum_input = simple_enum_input,
    .vidioc_g_input = simple_g_input,
    .vidioc_s_input = simple_s_input,
    .vidioc_enum_fmt_vid_cap = simple_enum_fmt,
    .vidioc_g_fmt_vid_cap = simple_g_fmt,
    .vidioc_s_fmt_vid_cap = simple_s_fmt,
    .vidioc_reqbufs = vb2_ioctl_reqbufs,
    .vidioc_querybuf = vb2_ioctl_querybuf,
    .vidioc_qbuf = vb2_ioctl_qbuf,
    .vidioc_dqbuf = vb2_ioctl_dqbuf,
    .vidioc_streamon = vb2_ioctl_streamon,
    .vidioc_streamoff = vb2_ioctl_streamoff,
};

static int simple_probe(struct platform_device *pdev)
{
    int ret;
    struct v4l2_format fmt = {0};

    dev_info(&pdev->dev, "Device probed\n");

    simple_dev = kzalloc(sizeof(*simple_dev), GFP_KERNEL);
    if (!simple_dev)
        return -ENOMEM;

    mutex_init(&simple_dev->lock);
    INIT_LIST_HEAD(&simple_dev->buffers);

    simple_dev->input_index = 0;
    atomic_set(&simple_dev->sequence, 0);
    timer_setup(&simple_dev->frame_timer, frame_timer_callback, 0);
    strcpy(simple_dev->v4l2_dev.name, "v4l2_dev");

    /* 初始化媒体设备 */
    strscpy(simple_dev->mdev.model, DRV_NAME, sizeof(simple_dev->mdev.model));
    strscpy(simple_dev->mdev.driver_name, DRV_NAME, sizeof(simple_dev->mdev.driver_name));
    simple_dev->mdev.dev = &pdev->dev;  // 使用平台设备时设置
    media_device_init(&simple_dev->mdev);
    simple_dev->v4l2_dev.mdev = &simple_dev->mdev;

    /* 初始化V4L2设备 */
    ret = v4l2_device_register(&pdev->dev, &simple_dev->v4l2_dev);
    if (ret < 0)
        goto free_dev;

    /* 初始化子设备 */
    v4l2_subdev_init(&simple_dev->subdev, &simple_subdev_ops);
    strscpy(simple_dev->subdev.name, "simple-subdev", sizeof(simple_dev->subdev.name));
    simple_dev->subdev.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
    simple_dev->subdev.entity.function = MEDIA_ENT_F_IO_V4L;

    /* 初始化子设备pads */
    simple_dev->subdev_pads[0].flags = MEDIA_PAD_FL_SINK;    // 输入pad
    simple_dev->subdev_pads[1].flags = MEDIA_PAD_FL_SOURCE;  // 输出pad

    ret = media_entity_pads_init(&simple_dev->subdev.entity, 2, simple_dev->subdev_pads);
    if (ret < 0)
        goto unreg_v4l2;

    ret = v4l2_device_register_subdev(&simple_dev->v4l2_dev, &simple_dev->subdev);
    if (ret < 0)
        goto cleanup_entity;

    /* 设置默认格式 */
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = DEFAULT_WIDTH;
    fmt.fmt.pix.height = DEFAULT_HEIGHT;
    fmt.fmt.pix.pixelformat = PIXEL_FORMAT;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    fmt.fmt.pix.bytesperline = DEFAULT_WIDTH * 3;
    fmt.fmt.pix.sizeimage = fmt.fmt.pix.bytesperline * DEFAULT_HEIGHT;
    fmt.fmt.pix.colorspace = V4L2_COLORSPACE_SRGB;
    simple_dev->format = fmt.fmt.pix;

    /* 初始化vb2队列 */
    simple_dev->vb_queue.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    simple_dev->vb_queue.io_modes = VB2_MMAP | VB2_USERPTR | VB2_READ;
    simple_dev->vb_queue.drv_priv = simple_dev;
    simple_dev->vb_queue.buf_struct_size = sizeof(struct simple_buffer);
    simple_dev->vb_queue.ops = &vb2_ops;
    simple_dev->vb_queue.mem_ops = &vb2_vmalloc_memops;
    simple_dev->vb_queue.timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
    ret = vb2_queue_init(&simple_dev->vb_queue);
    if (ret < 0)
        goto cleanup_video_entity;

    /* 初始化video_device */
    simple_dev->vdev = (struct video_device){
        .name = VIDEO_NAME,
        .v4l2_dev = &simple_dev->v4l2_dev,
        .fops = &simple_fops,
        .ioctl_ops = &simple_ioctl_ops,
        .release = video_device_release_empty,
        .device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING,
    };

    video_set_drvdata(&simple_dev->vdev, simple_dev);

    /* 初始化视频设备media entity */
    simple_dev->vdev.entity.function = MEDIA_ENT_F_IO_V4L;
    simple_dev->video_pad.flags = MEDIA_PAD_FL_SINK;  // 视频设备是接收端
    ret = media_entity_pads_init(&simple_dev->vdev.entity, 1, &simple_dev->video_pad);
    if (ret < 0)
        goto unreg_subdev;

    /* 注册视频设备 */
    ret = video_register_device(&simple_dev->vdev, VFL_TYPE_VIDEO, -1);
    if (ret < 0)
        goto cleanup_video_entity;

    /* 创建媒体链路：子设备输出pad -> 视频设备输入pad */
    ret = media_create_pad_link(&simple_dev->subdev.entity, 1, &simple_dev->vdev.entity, 0,
                                MEDIA_LNK_FL_ENABLED);
    if (ret) {
        ret = -ENOMEM;
        goto unreg_video;
    }

    simple_dev->vdev.queue = &simple_dev->vb_queue;
    simple_dev->vdev.lock = &simple_dev->lock;
    spin_lock_init(&simple_dev->irqlock);

    /* 注册媒体设备 */
    ret = media_device_register(&simple_dev->mdev);
    if (ret < 0)
        goto unreg_video;

    pr_info("V4L2 driver with subdev and media controller support loaded\n");
    return 0;

unreg_video:
    video_unregister_device(&simple_dev->vdev);
cleanup_video_entity:
    media_entity_cleanup(&simple_dev->vdev.entity);
unreg_subdev:
    v4l2_device_unregister_subdev(&simple_dev->subdev);
cleanup_entity:
    media_entity_cleanup(&simple_dev->subdev.entity);
unreg_v4l2:
    v4l2_device_unregister(&simple_dev->v4l2_dev);
free_dev:
    kfree(simple_dev);
    return ret;
    return 0;
}

static void simple_remove(struct platform_device *pdev)
{
    dev_info(&pdev->dev, "Device removed\n");
    if (simple_dev) {
        /* 确保定时器被停止 */
        timer_delete_sync(&simple_dev->frame_timer);

        media_device_unregister(&simple_dev->mdev);
        video_unregister_device(&simple_dev->vdev);
        media_entity_cleanup(&simple_dev->vdev.entity);
        v4l2_device_unregister_subdev(&simple_dev->subdev);
        media_entity_cleanup(&simple_dev->subdev.entity);
        v4l2_device_unregister(&simple_dev->v4l2_dev);
        media_device_cleanup(&simple_dev->mdev);
        kfree(simple_dev);
    }
}

static const struct of_device_id simple_hw_of_match[] = {
    {
        .compatible = DRV_NAME,
    },
};

static struct platform_driver simple_driver = {
    .driver =
        {
            .name = DRV_NAME,
            .of_match_table = of_match_ptr(simple_hw_of_match),
            .owner = THIS_MODULE,
        },
    .probe = simple_probe,
    .remove = simple_remove,
};

static struct platform_device *global_plat_dev;

static void __exit simple_exit(void)
{
    platform_device_unregister(global_plat_dev);
}

static int __init simple_init(void)
{
    int ret = platform_driver_register(&simple_driver);
    if (ret) {
        pr_err("failed to regiter simple_driver\n");
        return ret;
    }

    global_plat_dev = platform_device_alloc(DRV_NAME, PLATFORM_DEVID_AUTO);
    if (global_plat_dev) {
        platform_device_add(global_plat_dev);
    } else {
        pr_err("failed to alloc platform device\n");
    }

    return 0;
}

module_init(simple_init);
module_exit(simple_exit);

MODULE_AUTHOR("Your Name");
MODULE_DESCRIPTION("Complete V4L2 Driver with Frame Generation, Subdev and Media Controller");
MODULE_LICENSE("GPL");
