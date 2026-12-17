#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2412763
#define BIG_STRIDE 0x7fffffffU

static int proc_stride_comp_f(void *a, void *b)
{
    uint32_t left = le2proc(a, lab6_run_pool)->lab6_stride;
    uint32_t right = le2proc(b, lab6_run_pool)->lab6_stride;
    uint32_t delta = left - right;
    if (delta == 0) {
        return 0;
    }
    /* Runnable strides are within BIG_STRIDE of one another. */
    return delta > BIG_STRIDE ? -1 : 1;
}

static void stride_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->lab6_run_pool = NULL;
    rq->stride_floor = 0;
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void stride_place_waking(struct run_queue *rq, struct proc_struct *proc)
{
    /* A sleeper's old modular value may no longer be in the active window. */
    proc->lab6_stride = rq->stride_floor;
}

static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL);
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool,
                                         &proc->lab6_run_pool, proc_stride_comp_f);
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice) {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num++;
}

static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && rq->proc_num > 0);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool,
                                         &proc->lab6_run_pool, proc_stride_comp_f);
    skew_heap_init(&proc->lab6_run_pool);
    proc->rq = NULL;
    rq->proc_num--;
}

static uint32_t stride_step(uint32_t weight)
{
    uint32_t step = BIG_STRIDE / (weight == 0 ? 1 : weight);
    return step == 0 ? 1 : step;
}

static void stride_reweight(struct proc_struct *proc, uint32_t new_weight)
{
    proc->lab6_stride -= stride_step(proc->lab6_priority);
    proc->lab6_stride += stride_step(new_weight);
}

static struct proc_struct *stride_pick_next(struct run_queue *rq)
{
    if (rq->lab6_run_pool == NULL) {
        return NULL;
    }
    struct proc_struct *proc = le2proc(rq->lab6_run_pool, lab6_run_pool);
    rq->stride_floor = proc->lab6_stride;
    /* schedule() removes this root before the next queue operation. */
    proc->lab6_stride += stride_step(proc->lab6_priority);
    return proc;
}

static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    default_sched_class.proc_tick(rq, proc);
}

struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
    .place_waking = stride_place_waking,
    .reweight = stride_reweight,
};
