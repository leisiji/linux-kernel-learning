#include <vmlinux.h>

#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>

static bool record_start = false;

static u64 irq_count[1024] = {0};

SEC("tp/irq/irq_handler_entry")
int handle_irq_enter(struct trace_event_raw_irq_handler_entry *ctx)
{
    int irq = ctx->irq;

    if (!record_start) {
        return 0;
    }

    if (irq < (sizeof(irq_count) / sizeof(irq_count[0]))) {
        irq_count[irq]++;
    }

    return 0;
}

SEC("tp/rcu/rcu_stall_warning")
int handle_rcu_stall(struct trace_event_raw_rcu_stall_warning *ctx)
{
    int i;

    if (!record_start) {
        record_start = true;
    } else {
        int irq, irq_next;
        u64 count;
        bpf_printk("record:\n");
        for (i = 0; i < sizeof(irq_count) / sizeof(irq_count[0]); i++) {
            if (irq_count[i] != 0) {
                bpf_printk("irq %d, count: %u\n", i, irq_count[i]);
            }
        }
    }

    return 0;
}

char _license[] SEC("license") = "GPL";
