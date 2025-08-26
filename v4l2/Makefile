# obj-m += hello.o
obj-m += v4l2_driver.o

all:
	make -C /home/ye/github/linux-stable/ ARCH=arm LLVM=1 M=$(PWD) modules
	arm-linux-gnueabihf-gcc v4l2_test.c
