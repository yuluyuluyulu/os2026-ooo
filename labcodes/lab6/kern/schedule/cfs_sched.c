#include <assert.h>
#include <clock.h>
#include <default_sched.h>
#include <proc.h>

#define CFS_BASE_WEIGHT 1024UL
#define CFS_GRANULARITY (CLOCK_TICK_CYCLES * CFS_BASE_WEIGHT)

static int cfs_compare(void *a, void *b)
{
    struct proc_struct *left = le2proc(a, lab6_run_pool);
    struct proc_struct *right = le2proc(b, lab6_run_pool);
    if (left->vruntime != right->vruntime) {
        return left->vruntime < right->vruntime ? -1 : 1;
    }
    if (left->enqueue_order == right->enqueue_order) {
        return 0;
    }
    return left->enqueue_order < right->enqueue_order ? -1 : 1;
}

static struct proc_struct *cfs_first(struct run_queue *rq)
{
    return rq->lab6_run_pool == NULL ? NULL : le2proc(rq->lab6_run_pool, lab6_run_pool);
}

static void cfs_init(struct run_queue *rq)
{
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    rq->min_vruntime = 0;
    rq->enqueue_sequence = 0;
}

static void cfs_place_waking(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->vruntime < rq->min_vruntime) {
        proc->vruntime = rq->min_vruntime;
    }
}

static void cfs_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL);
    proc->enqueue_order = rq->enqueue_sequence++;
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool, &proc->lab6_run_pool, cfs_compare);
    rq->proc_num++;
    proc->rq = rq;
}

static void cfs_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && rq->proc_num > 0);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool, &proc->lab6_run_pool, cfs_compare);
    skew_heap_init(&proc->lab6_run_pool);
    rq->proc_num--;
    proc->rq = NULL;
}

static struct proc_struct *cfs_pick_next(struct run_queue *rq)
{
    struct proc_struct *proc = cfs_first(rq);
    if (proc != NULL) {
        proc->exec_start = clock_read_time();
    }
    return proc;
}

static void cfs_account(struct run_queue *rq, struct proc_struct *proc)
{
    uint64_t now = clock_read_time();
    uint64_t elapsed = now - proc->exec_start;
    proc->exec_start = now;
    uint32_t weight = proc->lab6_priority == 0 ? 1 : proc->lab6_priority;
    proc->vruntime += elapsed * CFS_BASE_WEIGHT / weight;

    struct proc_struct *waiting = cfs_first(rq);
    uint64_t minimum = proc->vruntime;
    if (waiting != NULL && waiting->vruntime < minimum) {
        minimum = waiting->vruntime;
    }
    if (minimum > rq->min_vruntime) {
        rq->min_vruntime = minimum;
    }
}

static void cfs_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    cfs_account(rq, proc);
    struct proc_struct *waiting = cfs_first(rq);
    if (waiting != NULL && proc->vruntime > waiting->vruntime &&
        proc->vruntime - waiting->vruntime >= CFS_GRANULARITY) {
        proc->need_resched = 1;
    }
}

struct sched_class cfs_sched_class = {
    .name = "CFS_scheduler",
    .init = cfs_init,
    .enqueue = cfs_enqueue,
    .dequeue = cfs_dequeue,
    .pick_next = cfs_pick_next,
    .proc_tick = cfs_proc_tick,
    .place_waking = cfs_place_waking,
    .put_prev = cfs_account,
};
