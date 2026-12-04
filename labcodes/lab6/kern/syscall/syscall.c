#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <error.h>
#include <vmm.h>
#include <clock.h>


//lab5 请补充你在lab5中的代码
//lab5 function1 2412930
static int sys_exit(uint64_t arg[])
{
    return do_exit((int)arg[0]);
}

static int sys_fork(uint64_t arg[])
{
    return do_fork(0, current->tf->gpr.sp, current->tf);
}

static int sys_wait(uint64_t arg[])
{
    return do_wait((int)arg[0], (int *)arg[1]);
}

static int sys_exec(uint64_t arg[])
{
    return do_execve((const char *)arg[0], arg[1], (unsigned char *)arg[2], arg[3]);
}

static int sys_yield(uint64_t arg[])
{
    return do_yield();
}

static int sys_kill(uint64_t arg[])
{
    return do_kill((int)arg[0]);
}

static int sys_getpid(uint64_t arg[])
{
    return current->pid;
}

static int sys_putc(uint64_t arg[])
{
    cputchar((int)arg[0]);
    return 0;
}

static int sys_pgdir(uint64_t arg[])
{
    struct mm_struct *mm = current->mm;
    if (mm == NULL) {
        return -E_INVAL;
    }
    cprintf("user page mappings for pid %d\n", current->pid);
    list_entry_t *head = &mm->mmap_list;
    for (list_entry_t *le = list_next(head); le != head; le = list_next(le)) {
        struct vma_struct *vma = le2vma(le, list_link);
        cprintf("  %016lx-%016lx %c%c%c\n", vma->vm_start, vma->vm_end,
                vma->vm_flags & VM_READ ? 'r' : '-',
                vma->vm_flags & VM_WRITE ? 'w' : '-',
                vma->vm_flags & VM_EXEC ? 'x' : '-');
        uintptr_t va = vma->vm_start;
        while (va < vma->vm_end) {
            pte_t *pte = get_pte(mm->pgdir, va, 0);
            uint32_t flags = pte == NULL ? 0 : *pte & (PTE_USER | PTE_COW);
            uintptr_t end = va + PGSIZE;
            while (end < vma->vm_end) {
                pte_t *next = get_pte(mm->pgdir, end, 0);
                uint32_t next_flags = next == NULL ? 0 : *next & (PTE_USER | PTE_COW);
                if (next_flags != flags) {
                    break;
                }
                end += PGSIZE;
            }
            cprintf("    %016lx-%016lx PTE flags 0x%x\n", va, end, flags);
            va = end;
        }
    }
    return 0;
}

static int sys_gettime(uint64_t arg[])
{
    return (int)(ticks * 10);
}

static int sys_lab6_set_priority(uint64_t arg[])
{
    lab6_set_priority((uint32_t)arg[0]);
    return 0;
}

static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
    [SYS_gettime] = sys_gettime,
    [SYS_lab6_set_priority] = sys_lab6_set_priority,
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

void syscall(void)
{
    struct trapframe *tf = current->tf;
    uint64_t number = tf->gpr.a0;
    uint64_t arg[] = {tf->gpr.a1, tf->gpr.a2, tf->gpr.a3, tf->gpr.a4, tf->gpr.a5};
    int ret = -E_INVAL;
    if (number < NUM_SYSCALLS && syscalls[number] != NULL) {
        ret = syscalls[number](arg);
    }
    tf->gpr.a0 = ret;
}
