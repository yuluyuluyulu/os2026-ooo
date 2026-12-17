#include <stdio.h>
#include <ulib.h>

#define JOBS 4
#define WORK_PER_UNIT 2000000U

static void run_work(unsigned int units)
{
    volatile uint32_t value = 1;
    for (unsigned int i = 0; i < units * WORK_PER_UNIT; i++) {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
    }
    assert(value != 0);
}

static void run_case(const char *name, const unsigned int work[JOBS])
{
    int pids[JOBS];
    unsigned int arrival[JOBS];
    unsigned int origin = gettime_msec();
    for (int i = 0; i < JOBS; i++) {
        lab6_setpriority(work[i]);
        arrival[i] = gettime_msec() - origin;
        int pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            unsigned int start = gettime_msec() - origin;
            run_work(work[i]);
            unsigned int finish = gettime_msec() - origin;
            assert(start <= finish && finish < 32768);
            exit((int)((start << 16) | finish));
        }
        pids[i] = pid;
    }
    lab6_setpriority(1);

    for (int i = 0; i < JOBS; i++) {
        int result;
        assert(waitpid(pids[i], &result) == 0 && result >= 0);
        unsigned int start = (unsigned int)result >> 16;
        unsigned int finish = (unsigned int)result & 0xffffU;
        cprintf("BENCH %s job=%d work=%u arrival=%u start=%u finish=%u\n",
                name, i + 1, work[i], arrival[i], start, finish);
    }
}

int main(void)
{
    const unsigned int long_first[JOBS] = {8, 2, 2, 2};
    const unsigned int short_first[JOBS] = {2, 2, 2, 8};
    const unsigned int equal[JOBS] = {4, 4, 4, 4};
    run_case("long-first", long_first);
    run_case("short-first", short_first);
    run_case("equal", equal);
    return 0;
}
