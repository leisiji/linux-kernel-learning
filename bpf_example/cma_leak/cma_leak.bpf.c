#include <vmlinux.h>

#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>

struct alloc_info {
    u64 size;
    u32 stack_id;
};

struct {
    __uint(type, BPF_MAP_TYPE_HASH);
    __uint(max_entries, 10000);
    __type(key, u64);  // pfn 作为 key
    __type(value, struct alloc_info);  // stack id 作为 value
} alloc_map SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_STACK_TRACE);
    __type(key, u32);
    // value_size 必须 <= "内核允许的最大栈深度 × sizeof(u64)"
    __uint(value_size, 3 * sizeof(u64));
    __uint(max_entries, 10000);
} stack_traces SEC(".maps");

struct event {
    int reserved;
};

SEC("tp/cma/cma_alloc_finish")
int handle_cma_alloc(struct trace_event_raw_cma_alloc_finish *ctx)
{
    u64 pfn = ctx->pfn;
    u64 size = ctx->count * 4096;  // 页转字节
    // static int a = 0;

    struct alloc_info info = {
        .size = size,
        .stack_id = bpf_get_stackid(ctx, &stack_traces, 0),
    };
    bpf_map_update_elem(&alloc_map, &pfn, &info, BPF_ANY);
    // int tmp = __sync_fetch_and_add(&a, size);
    // if (tmp >= (10 * 1024 * 1024)) {
    //     if (__sync_val_compare_and_swap(&a, tmp, 0)) {
    //         struct event e;
    //         bpf_ringbuf_submit(&e, 0);
    //     }
    // }
    return 0;
}

// 挂载CMA释放跟踪点
SEC("tracepoint/cma/cma_release")
int handle_cma_release(struct trace_event_raw_cma_release *ctx)
{
    u64 pfn = ctx->pfn;
    bpf_map_delete_elem(&alloc_map, &pfn);
    return 0;
}
char _license[] SEC("license") = "GPL";
