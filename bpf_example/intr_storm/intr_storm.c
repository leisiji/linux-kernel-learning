#include <bpf/libbpf.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include "intr_storm.skel.h"

static int libbpf_print_fn(enum libbpf_print_level lvl, const char *fmt, va_list args)
{
    return vfprintf(stderr, fmt, args);
}

int main(int argc, char *argv[])
{
    struct intr_storm_bpf *skel;
    int err;

    libbpf_set_print(libbpf_print_fn);

    skel = intr_storm_bpf__open();
    if (!skel) {
        printf("failed to open bpf program\n");
        return -1;
    }

    err = intr_storm_bpf__load(skel);
    if (err) {
        printf("failed to load bpf program\n");
        return -1;
    }

    err = intr_storm_bpf__attach(skel);
    if (err) {
        printf("failed to attach bpf program\n");
        return -1;
    }

    while (1) {
        sleep(1);
    }

    return 0;
}
