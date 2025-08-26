#include <bpf/libbpf.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include "cma_leak.skel.h"

struct alloc_info {
    uint64_t size;
    uint32_t stack_id;
};

static int libbpf_print_fn(enum libbpf_print_level lvl, const char *fmt, va_list args)
{
    return vfprintf(stderr, fmt, args);
}

int main(int argc, char **argv)
{
    struct cma_leak_bpf *skel;
    int err;

    libbpf_set_print(libbpf_print_fn);  // 设置调试输出

    // 加载BPF骨架
    skel = cma_leak_bpf__open();
    if (!skel) {
        fprintf(stderr, "Failed to open BPF skeleton\n");
        return 1;
    }

    // 重定位和加载BPF程序
    err = cma_leak_bpf__load(skel);
    if (err) {
        fprintf(stderr, "Failed to load BPF skeleton: %d\n", err);
        goto cleanup;
    }

    err = cma_leak_bpf__attach(skel);
    if (err) {
        fprintf(stderr, "Failed to attach BPF programs: %d\n", err);
        goto cleanup;
    }

    printf("Monitoring CMA leaks... Ctrl+C to stop\n");

    while (1) {
        uint64_t pfn1 = -1, pfn2;
        int count = 0;
        while (0 == bpf_map__get_next_key(skel->maps.alloc_map, &pfn1, &pfn2, sizeof(pfn2))) {
            struct alloc_info info;
            int ret = bpf_map__lookup_elem(skel->maps.alloc_map, &pfn2, sizeof(pfn2), &info,
                                           sizeof(info), 0);
            if (ret == 0) {
                uint64_t stack_traces[3] = {0};
                printf("pfn-%d: %llu, size: %llu\n", count, pfn2, info.size);
                ret = bpf_map__lookup_elem(skel->maps.stack_traces, &info.stack_id,
                                           sizeof(info.stack_id), stack_traces,
                                           sizeof(stack_traces), 0);
                if (ret == 0) {
                    char sym_name[256];
                    for (int i = 0; i < sizeof(stack_traces) / sizeof(stack_traces[0]); i++) {
                        if (stack_traces[i] == 0) {
                            break;
                        }
                        printf("addr: %llx\n", stack_traces[i]);
                    }
                }
            }
            count++;
            pfn1 = pfn2;
        }
        sleep(5);
    }

cleanup:
    cma_leak_bpf__destroy(skel);
    return err;
}
