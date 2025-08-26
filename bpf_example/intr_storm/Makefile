APP = bpf_test
SOURCE := intr_storm
BPF_SRC = $(SOURCE).bpf.c
USER_SRC = $(SOURCE).c
TMP_OBJECT = $(patsubst %.c,%.o,$(BPF_SRC)).tmp
TMP_SKELTON = $(patsubst %.c,%.o,$(BPF_SRC))
ARCH = arm
CC = arm-linux-gnueabihf-gcc
# ARCH = x86
# CC = gcc

# 依赖路径
LIBBPF_DIR = $(HOME)/github/linux/libbpf-bootstrap
BPFTOOL = bpftool

VMLINUX := $(LIBBPF_DIR)/vmlinux.h/include/$(ARCH)/vmlinux.h
INCLUDES := -I$(LIBBPF_DIR)/libbpf/include/uapi -I$(dir $(VMLINUX))
CLANG_BPF_SYS_INCLUDES ?= $(shell clang -v -E - </dev/null 2>&1 \
	| sed -n '/<...> search starts here:/,/End of search list./{ s| \(/.*\)|-idirafter \1|p }')

ALL: $(APP)

$(APP): $(USER_SRC) $(BPF_SRC)
	clang -g -O2 -target bpf -D__TARGET_ARCH_$(ARCH) $(INCLUDES) $(CLANG_BPF_SYS_INCLUDES) -c $(BPF_SRC) -o $(TMP_OBJECT)
	$(BPFTOOL) gen object $(TMP_SKELTON) $(TMP_OBJECT)
	$(BPFTOOL) gen skeleton $(TMP_SKELTON) > $(SOURCE).skel.h
	$(CC) -o $@ $(USER_SRC) -I$(LIBBPF_DIR)/examples/c/.output/bpftool/bootstrap/libbpf/include/ -L$(LIBBPF_DIR)/examples/c/.output/ -L$(HOME)/github/linux/lib-arm/lib -lbpf -lelf -lz

clean:
	rm -f $(APP) $(SOURCE).skel.h
