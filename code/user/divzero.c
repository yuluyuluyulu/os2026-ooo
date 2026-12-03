#include <stdio.h>
#include <ulib.h>

int zero;

int
main(void) {
    int value;
    /* Exercise RV64 DIVW directly. Division by zero is undefined in C. */
    asm volatile("divw %0, %1, %2" : "=r"(value) : "r"(1), "r"(zero));
    cprintf("value is %d.\n", value);
    panic("FAIL: T.T\n");
}

