#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

// lab4 process setup and context switching

static int user_main(void *arg);
static int init_main(void *arg);

//lab5 function2 2412930 update alloc_proc
//lab6 function1-1 2412930 update alloc_proc
static struct proc_struct *alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(*proc));
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->pgdir = boot_pgdir_pa;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);
        proc->rq = NULL;
        list_init(&proc->run_link);
        proc->time_slice = 0;
        skew_heap_init(&proc->lab6_run_pool);
        proc->lab6_stride = 0;
        proc->lab6_priority = 1;
    }
    return proc;
}


// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, strnlen(name, PROC_NAME_LEN));
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}






// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}

//lab5 function2 2412930 update kernel_thread
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(tf));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry;
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

static void activate_pgdir(uintptr_t pgdir)
{
    write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) | (pgdir >> PGSHIFT));
    flush_tlb();
}

static void destroy_mm(struct mm_struct *mm)
{
    if (mm->pgdir != NULL) {
        exit_mmap(mm);
        put_pgdir(mm);
    }
    mm_destroy(mm);
}

//lab5 function3 2414063 update copy_mm
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *from = current->mm;
    if (from == NULL) {
        return 0;
    }
    struct mm_struct *mm = from;
    if (!(clone_flags & CLONE_VM)) {
        mm = mm_create();
        if (mm == NULL) {
            return -E_NO_MEM;
        }
        int ret = setup_pgdir(mm);
        if (ret == 0) {
            lock_mm(from);
            ret = dup_mmap(mm, from);
            unlock_mm(from);
        }
        if (ret != 0) {
            destroy_mm(mm);
            return ret;
        }
    }
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;
}

//lab5 function3 2414063
static void copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE) - 1;
    *proc->tf = *tf;
    if (!(tf->status & SSTATUS_SPP)) {
        proc->tf->gpr.a0 = 0;
    }
    proc->tf->gpr.sp = (tf->status & SSTATUS_SPP) ? (uintptr_t)proc->tf : esp;
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}

int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    int ret = -E_NO_FREE_PROC;
    struct proc_struct *proc;
    if (nr_process >= MAX_PROCESS) return ret;
    ret = -E_NO_MEM;
    if ((proc = alloc_proc()) == NULL) return ret;
    proc->parent = current;
    /* SJF uses the parent's declared hint for the child's first CPU burst. */
    proc->job_hint = current->lab6_priority;
    if (setup_kstack(proc) != 0) goto bad_proc;
    if ((ret = copy_mm(clone_flags, proc)) != 0) goto bad_stack;
    copy_thread(proc, stack, tf);
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        proc->pid = get_pid();
        hash_proc(proc);
        set_links(proc);
        wakeup_proc(proc);
    }
    local_intr_restore(intr_flag);
    return proc->pid;
bad_stack:
    put_kstack(proc);
bad_proc:
    kfree(proc);
    return ret;
}

//lab5 function2 2412930
static int load_icode(const unsigned char *binary, size_t size, struct mm_struct **result,
                      uintptr_t *entry)
{
    struct elfhdr elf;
    if (size < sizeof(elf)) {
        return -E_INVAL_ELF;
    }
    memcpy(&elf, binary, sizeof(elf));
    if (elf.e_magic != ELF_MAGIC || elf.e_elf[0] != 2 || elf.e_elf[1] != 1 ||
        elf.e_type != 2 || elf.e_machine != 243 || elf.e_phentsize != sizeof(struct proghdr) ||
        elf.e_phoff > size || elf.e_phnum > (size - elf.e_phoff) / sizeof(struct proghdr)) {
        return -E_INVAL_ELF;
    }

    struct mm_struct *mm = mm_create();
    if (mm == NULL) {
        return -E_NO_MEM;
    }
    int ret = setup_pgdir(mm);
    if (ret != 0) {
        goto fail;
    }
    bool entry_is_exec = 0;
    for (size_t i = 0; i < elf.e_phnum; i++) {
        struct proghdr ph;
        memcpy(&ph, binary + elf.e_phoff + i * sizeof(ph), sizeof(ph));
        if (ph.p_type != ELF_PT_LOAD) {
            continue;
        }
        ret = -E_INVAL_ELF;
        if (ph.p_filesz > ph.p_memsz || ph.p_offset > size ||
            ph.p_filesz > size - ph.p_offset) {
            goto fail;
        }
        if (ph.p_memsz == 0) {
            continue;
        }
        if (ph.p_va < USERBASE || ph.p_va >= USTACKTOP - USTACKSIZE ||
            ph.p_memsz > USTACKTOP - USTACKSIZE - ph.p_va) {
            goto fail;
        }

        uint32_t vm_flags = 0, perm = PTE_U;
        if (ph.p_flags & ELF_PF_R) { vm_flags |= VM_READ; perm |= PTE_R; }
        if (ph.p_flags & ELF_PF_W) { vm_flags |= VM_WRITE; perm |= PTE_R | PTE_W; }
        if (ph.p_flags & ELF_PF_X) { vm_flags |= VM_EXEC; perm |= PTE_X; }
        if (vm_flags == 0) {
            goto fail;
        }

        struct vma_struct *vma;
        ret = mm_map(mm, ph.p_va, ph.p_memsz, vm_flags, &vma);
        if (ret != 0) {
            goto fail;
        }
        uintptr_t file_end = ph.p_va + ph.p_filesz;
        for (uintptr_t va = vma->vm_start; va < vma->vm_end; va += PGSIZE) {
            struct Page *page = pgdir_alloc_page(mm->pgdir, va, perm);
            if (page == NULL) {
                ret = -E_NO_MEM;
                goto fail;
            }
            unsigned char *mapped = page2kva(page);
            memset(mapped, 0, PGSIZE);
            uintptr_t start = va < ph.p_va ? ph.p_va : va;
            uintptr_t end = va + PGSIZE < file_end ? va + PGSIZE : file_end;
            if (start < end) {
                memcpy(mapped + (start - va), binary + ph.p_offset + (start - ph.p_va),
                       end - start);
            }
        }
        if ((vm_flags & VM_EXEC) && elf.e_entry >= ph.p_va &&
            elf.e_entry < ph.p_va + ph.p_memsz) {
            entry_is_exec = 1;
        }
    }
    if (!entry_is_exec || (elf.e_entry & 1)) {
        ret = -E_INVAL_ELF;
        goto fail;
    }

    uintptr_t stack_base = USTACKTOP - USTACKSIZE;
    ret = mm_map(mm, stack_base, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL);
    if (ret != 0) {
        goto fail;
    }
    for (uintptr_t va = stack_base + PGSIZE; va < USTACKTOP; va += PGSIZE) {
        struct Page *page = pgdir_alloc_page(mm->pgdir, va, PTE_U | PTE_R | PTE_W);
        if (page == NULL) {
            ret = -E_NO_MEM;
            goto fail;
        }
        memset(page2kva(page), 0, PGSIZE);
    }
    *result = mm;
    *entry = elf.e_entry;
    return 0;
fail:
    destroy_mm(mm);
    return ret;
}

int do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    struct mm_struct *old = current->mm;
    char new_name[PROC_NAME_LEN + 1] = {0};
    if (len > PROC_NAME_LEN) {
        len = PROC_NAME_LEN;
    }
    if ((len != 0 && !copy_from_user(old, new_name, name, len, 0)) ||
        !user_mem_check(old, (uintptr_t)binary, size, 0)) {
        return -E_INVAL;
    }

    struct mm_struct *mm;
    uintptr_t entry;
    int ret = load_icode(binary, size, &mm, &entry);
    if (ret != 0) {
        return ret;
    }
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    activate_pgdir(current->pgdir);
    if (old != NULL && mm_count_dec(old) == 0) {
        destroy_mm(old);
    }

    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(*tf));
    tf->gpr.sp = USTACKTOP;
    tf->epc = entry;
    tf->status = SSTATUS_SPIE | SSTATUS_SUM;
    set_proc_name(current, new_name);
    asm volatile("fence.i" ::: "memory");
    return 0;
}

int do_wait(int pid, int *code_store)
{
    if (pid < 0) {
        return -E_BAD_PROC;
    }
    if (code_store != NULL && !user_mem_check(current->mm, (uintptr_t)code_store,
                                               sizeof(*code_store), 1)) {
        return -E_INVAL;
    }

    for (;;) {
        bool intr_flag;
        local_intr_save(intr_flag);
        struct proc_struct *child = pid == 0 ? current->cptr : find_proc(pid);
        if (child == NULL || child->parent != current) {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        if (pid == 0) {
            while (child != NULL && child->state != PROC_ZOMBIE) {
                child = child->optr;
            }
        }
        if (child != NULL && child->state == PROC_ZOMBIE) {
            if (code_store != NULL && !copy_to_user(current->mm, code_store, &child->exit_code,
                                                   sizeof(*code_store))) {
                local_intr_restore(intr_flag);
                return -E_FAULT;
            }
            unhash_proc(child);
            remove_links(child);
            local_intr_restore(intr_flag);
            put_kstack(child);
            kfree(child);
            return 0;
        }

        if (current->flags & PF_EXITING) {
            local_intr_restore(intr_flag);
            do_exit(-E_KILLED);
        }
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        local_intr_restore(intr_flag);
    }
}

//lab5 function4 2414063
int do_exit(int error_code)
{
    assert(current != idleproc && current != initproc);
    struct mm_struct *mm = current->mm;
    if (mm != NULL) {
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
        activate_pgdir(boot_pgdir_pa);
        if (mm_count_dec(mm) == 0) {
            destroy_mm(mm);
        }
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    current->state = PROC_ZOMBIE;
    current->exit_code = error_code;
    if (current->parent->wait_state == WT_CHILD) {
        wakeup_proc(current->parent);
    }
    while (current->cptr != NULL) {
        struct proc_struct *child = current->cptr;
        current->cptr = child->optr;
        if (current->cptr != NULL) {
            current->cptr->yptr = NULL;
        }
        child->parent = initproc;
        child->yptr = NULL;
        child->optr = initproc->cptr;
        if (child->optr != NULL) {
            child->optr->yptr = child;
        }
        initproc->cptr = child;
        if (child->state == PROC_ZOMBIE && initproc->wait_state == WT_CHILD) {
            wakeup_proc(initproc);
        }
    }
    schedule();
    local_intr_restore(intr_flag);
    panic("zombie process resumed");
}

int do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    int ret = -E_INVAL;
    struct proc_struct *proc = find_proc(pid);
    if (proc != NULL && proc != initproc && proc->state != PROC_ZOMBIE) {
        ret = -E_KILLED;
        if (!(proc->flags & PF_EXITING)) {
            proc->flags |= PF_EXITING;
            if (proc->wait_state & WT_INTERRUPTED) {
                wakeup_proc(proc);
            }
            ret = 0;
        }
    }
    local_intr_restore(intr_flag);
    return ret;
}

#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, sizeof(name) - 1, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)


//lab5 function2 2412930
static __attribute__((noinline)) int
kernel_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    register uintptr_t a0 asm("a0") = SYS_exec;
    register const char *a1 asm("a1") = name;
    register size_t a2 asm("a2") = len;
    register unsigned char *a3 asm("a3") = binary;
    register size_t a4 asm("a4") = size;
    asm volatile(".global kernel_execve_trap\n"
                 "kernel_execve_trap: ebreak"
                 : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a4) : "memory");
    return (int)a0;
}

static int user_main(void *arg)
{
#ifdef TEST
    return KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    return KERNEL_EXECVE(priority);
#endif
}

static int init_main(void *arg)
{
    size_t free_before = nr_free_pages() + kmalloc_slab_pages();
    size_t allocated_before = kallocated();
    int pid = kernel_thread(user_main, NULL, 0);
    assert(pid > 0);
    int code;
    assert(do_wait(pid, &code) == 0);
    while (do_wait(0, NULL) == 0) {
    }

    assert(nr_process == 2 && initproc->cptr == NULL);
    assert(list_next(&proc_list) == &initproc->list_link &&
           list_next(&initproc->list_link) == &proc_list);
    cprintf("all user-mode processes have quit.\n");
    assert(nr_free_pages() + kmalloc_slab_pages() == free_before);
    assert(kallocated() == allocated_before);
    cprintf("init check memory pass.\n");

    for (;;) {
        readline(NULL);
    }
}

void proc_init(void)
{
    list_init(&proc_list);
    for (int i = 0; i < HASH_LIST_SIZE; ++i) list_init(&hash_list[i]);
    idleproc = alloc_proc();
    assert(idleproc != NULL);
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    set_proc_name(idleproc, "idle");
    current = idleproc;
    nr_process = 1;
    int pid = kernel_thread(init_main, NULL, 0);
    assert(pid > 0);
    initproc = find_proc(pid);
    assert(initproc != NULL && initproc->pid == 1);
    set_proc_name(initproc, "init");
}

//LAB4 function3 2412763
void proc_run(struct proc_struct *proc)
{
    if (proc != current) {
        bool intr_flag;
        local_intr_save(intr_flag);
        {
            struct proc_struct *prev = current;
            current = proc;
            activate_pgdir(proc->pgdir);
            switch_to(&prev->context, &proc->context);
        }
        local_intr_restore(intr_flag);
    }
}

void cpu_idle(void)
{
    while (1) {
        if (current->need_resched) schedule();
    }
}

// For lab6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %u\n", priority);
    sched_set_priority(priority);
}
