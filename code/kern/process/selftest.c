#ifdef LAB4_SELFTEST
#include <assert.h>
#include <error.h>
#include <pmm.h>
#include <proc.h>
#include <sched.h>
#include <intr.h>
#include <riscv.h>
#include <sbi.h>
#include <stdio.h>

static volatile int progress[2];

static int worker(void *arg)
{
    int id = (intptr_t)arg;
    for (int i = 0; i < 4; ++i) {
        progress[id]++;
        schedule();
    }
    current->state = PROC_SLEEPING;
    schedule();
    panic("sleeping selftest thread was selected");
}

static void check_oom(void)
{
    size_t before = nr_free_pages();
    list_entry_t held;
    list_init(&held);
    struct Page *target = alloc_page(), *page;
    assert(target != NULL);
    while ((page = alloc_page()) != NULL) list_add(&held, &page->page_link);
    assert(nr_free_pages() == 0);
    /* First test failure before any page-table allocation. */
    uintptr_t va = 1UL << 30;
    assert(boot_pgdir_va[PDX1(va)] == 0);
    assert(page_insert(boot_pgdir_va, target, va, PTE_R) == -E_NO_MEM);
    assert(page_ref(target) == 0 && nr_free_pages() == 0);
    list_entry_t *le = list_next(&held);
    page = le2page(le, page_link);
    list_del(le);
    free_page(page);
    /* Only one free page: upper allocation succeeds, lower allocation fails. */
    assert(page_insert(boot_pgdir_va, target, va, PTE_R) == -E_NO_MEM);
    assert(boot_pgdir_va[PDX1(va)] == 0);
    assert(page_ref(target) == 0 && nr_free_pages() == 1);
    /* A warmed SLOB arena can allocate the PCB, but not the two-page stack. */
    list_entry_t *first = list_next(&proc_list), *last = list_prev(&proc_list);
    assert(kernel_thread(worker, NULL, 0) == -E_NO_MEM);
    assert(first == list_next(&proc_list) && last == list_prev(&proc_list));
    assert(nr_free_pages() == 1);
    while (!list_empty(&held)) {
        le = list_next(&held);
        page = le2page(le, page_link);
        list_del(le);
        free_page(page);
    }
    free_page(target);
    assert(nr_free_pages() == before);
    cprintf("[Selftest OOM rollback] PASS\n");
}

void lab4_selftest(void)
{
    check_oom();
    struct proc_struct *self = current;
    int pids[2];
    for (int i = 0; i < 2; ++i) {
        pids[i] = kernel_thread(worker, (void *)(intptr_t)i, 0);
        assert(pids[i] > 1);
        struct proc_struct *p = find_proc(pids[i]);
        assert(p != NULL && p->parent == self && p->mm == NULL);
        assert(p->pgdir == self->pgdir && p->tf->gpr.a0 == 0);
        assert(p->tf->gpr.sp == (uintptr_t)p->tf);
        assert((p->context.sp & 15) == 0);
    }
    intr_disable();
    schedule();
    assert((read_csr(sstatus) & SSTATUS_SIE) == 0);
    intr_enable();
    for (int i = 0; i < 8; ++i) schedule();
    assert(read_csr(sstatus) & SSTATUS_SIE);
    assert(current == self && progress[0] == 4 && progress[1] == 4);
    assert(find_proc(pids[0])->state == PROC_SLEEPING);
    assert(find_proc(pids[1])->state == PROC_SLEEPING);
    assert((read_csr(satp) >> 60) == SATP_MODE_SV39);
    assert((read_csr(satp) & SATP64_PPN) == (self->pgdir >> PGSHIFT));
    cprintf("[Selftest switch and interrupt state] PASS\n");
    cprintf("LAB4 SELFTEST ALL PASS\n");
    sbi_shutdown();
    panic("SBI shutdown returned");
}
#endif
