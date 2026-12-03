#include <defs.h>
#include <error.h>
#include <stdio.h>
#include <ulib.h>

#define PAGE_SIZE 4096
#define ALIGNED __attribute__((aligned(PAGE_SIZE)))

static volatile int child_writes ALIGNED = 11;
static volatile int parent_writes ALIGNED = 23;
static volatile int status_slot ALIGNED = -1;
static const int read_only = 71;

int main(void)
{
    /* A rejected ELF must leave the calling process runnable. */
    static const unsigned char invalid_elf[] = {0};
    assert(exec("bad", 3, invalid_elf, sizeof(invalid_elf)) == -E_INVAL_ELF);

    int pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        assert(child_writes == 11 && parent_writes == 23 && status_slot == -1);
        child_writes = 31;
        exit(child_writes);
    }
    assert(waitpid(pid, (int *)&read_only) == -E_INVAL);
    assert(*(const volatile int *)&read_only == 71);
    assert(waitpid(pid, (int *)&status_slot) == 0);
    assert(status_slot == 31 && child_writes == 11);
    cprintf("cow: child write isolated, read-only copyout rejected\n");

    /* waitpid writes a still-shared page while an observer child retains it. */
    status_slot = -1;
    int writer = fork();
    assert(writer >= 0);
    if (writer == 0) {
        exit(37);
    }
    int observer = fork();
    assert(observer >= 0);
    if (observer == 0) {
        for (;;) {
            assert(status_slot == -1);
            yield();
        }
    }
    assert(waitpid(writer, (int *)&status_slot) == 0);
    assert(status_slot == 37);
    yield();
    assert(kill(observer) == 0);
    int observer_status = -1;
    assert(waitpid(observer, &observer_status) == 0 && observer_status == -E_KILLED);
    cprintf("cow: kernel copyout isolated from sibling mapping\n");

    /* Wait leaves an exclusive COW page. Writing it can reuse the same page. */
    cprintf("cow: mappings before exclusive write\n");
    print_pgdir();
    parent_writes = 53;
    assert(parent_writes == 53);
    cprintf("cow: mappings after exclusive write\n");
    print_pgdir();

    /* A parent store while a child retains the old physical page. */
    pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        exit(parent_writes);
    }
    parent_writes = 59;
    assert(waitpid(pid, (int *)&status_slot) == 0);
    assert(parent_writes == 59 && status_slot == 53);
    cprintf("cow: parent write isolated\n");
    cprintf("cow pass.\n");
    return 0;
}
