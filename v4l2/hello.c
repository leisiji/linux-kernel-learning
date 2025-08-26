#include <linux/module.h>   // 包含内核模块基本功能
#include <linux/kernel.h>   // 包含 printk 和内核日志级别
#include <linux/init.h>     // 包含 __init 和 __exit 宏

// 模块初始化函数
static int __init hello_init(void)
{
    printk(KERN_INFO "Hello, World!\n");  // 内核空间打印函数
    return 0;  // 返回 0 表示成功
}

// 模块清理函数
static void __exit hello_exit(void)
{
    printk(KERN_INFO "Goodbye, World!\n");
}

// 注册模块入口和出口
module_init(hello_init);
module_exit(hello_exit);

// 模块元信息
MODULE_LICENSE("GPL");              // 开源许可证
MODULE_AUTHOR("Your Name");         // 作者名
MODULE_DESCRIPTION("Hello World");  // 模块描述
MODULE_VERSION("0.1");              // 版本号
