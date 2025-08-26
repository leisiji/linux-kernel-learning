# libbpf-bootstrap examples (based on arm)

libbpf-bootstrap 需要依赖 libz 和 libelf，单独编译

```bash
export LIB_PATH=${HOME}/github/linux/lib-arm

# zlib
CHOST=arm-linux-gnueabihf ../configure --prefix=${LIB_PATH}
make install

# libelf: https://mirrors.tuna.tsinghua.edu.cn/sourceware/elfutils/
mkdir build && cd build
../configure --host=arm-linux-gnueabihf CC=arm-linux-gnueabihf-gcc --prefix=$LIB_PATH  \
        --disable-demangler LDFLAGS="-L${LIB_PATH}/lib -lz" CFLAGS="-I${LIB_PATH}/include" \
        CPPFLAGS="-I${LIB_PATH}/include" \
        --prefix=${LIB_PATH}
make install

# libbpf-bootstrap
cd examples/c
CROSS_COMPILE=arm-linux-gnueabihf-g ARCH=arm EXTRA_CFLAGS="-I${LIB_PATH}/include" \
    EXTRA_LDFLAGS="-L${LIB_PATH}/lib"  BUILD_STATIC_ONLY=y make minimal -j4 V=1
```

还需要生成 vmlinux.h

```bash
bpftool btf dump file vmlinux  format c > vmlinux.h
```

## cma_leak
