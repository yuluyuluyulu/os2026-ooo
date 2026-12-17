#include <proc.h>
#include <default_sched.h>

/* FIFO and non-preemptive SJF share RR's intrusive-list bookkeeping. */
static void batch_init(struct run_queue *rq)
{
    default_sched_class.init(rq);
}

static void batch_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    default_sched_class.enqueue(rq, proc);
}

static void batch_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    default_sched_class.dequeue(rq, proc);
}

static void batch_tick(struct run_queue *rq, struct proc_struct *proc)
{
    /* A burst continues until the task blocks, exits or yields. */
}

static struct proc_struct *fifo_pick_next(struct run_queue *rq)
{
    return default_sched_class.pick_next(rq);
}

static struct proc_struct *sjf_pick_next(struct run_queue *rq)
{
    struct proc_struct *shortest = NULL;
    list_entry_t *head = &rq->run_list;
    for (list_entry_t *entry = list_next(head); entry != head; entry = list_next(entry)) {
        struct proc_struct *proc = le2proc(entry, run_link);
        if (shortest == NULL || proc->job_hint < shortest->job_hint) {
            shortest = proc;
        }
    }
    return shortest;
}

struct sched_class fifo_sched_class = {
    .name = "FIFO_scheduler",
    .init = batch_init,
    .enqueue = batch_enqueue,
    .dequeue = batch_dequeue,
    .pick_next = fifo_pick_next,
    .proc_tick = batch_tick,
};

struct sched_class sjf_sched_class = {
    .name = "SJF_scheduler",
    .init = batch_init,
    .enqueue = batch_enqueue,
    .dequeue = batch_dequeue,
    .pick_next = sjf_pick_next,
    .proc_tick = batch_tick,
};
