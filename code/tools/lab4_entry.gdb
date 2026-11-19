set pagination off
set confirm off
file bin/kernel
target remote localhost:1235
hbreak switch_to
continue
set $from = (struct context *)$a0
set $to = (struct context *)$a1
set $first_ra = $to->ra
set $first_sp = $to->sp
printf "CONTEXT: size=%d, current pid=%d, SIE=%d\n", sizeof(struct context), current->pid, ($sstatus & 2) != 0
p/x *$to
p/x $satp
if sizeof(struct context) != 112 || current->pid != 1 || ($sstatus & 2) != 0
  quit 1
end
disable 1
thbreak forkret
continue
printf "FORKRET: PC matches context.ra=%d, SP matches context.sp=%d\n", $pc == $first_ra, $sp == $first_sp
if $pc != $first_ra || $sp != $first_sp
  quit 1
end
set $entry_pc = current->tf->epc
set $entry_sp = current->tf->gpr.sp
set $fn = current->tf->gpr.s0
set $arg = current->tf->gpr.s1
thbreak kernel_thread_entry
continue
printf "SRET: PC=%d, SP=%d, fn=%d, arg=%d, SIE=%d\n", $pc == $entry_pc, $sp == $entry_sp, $s0 == $fn, $s1 == $arg, ($sstatus & 2) != 0
if $pc != $entry_pc || $sp != $entry_sp || $s0 != $fn || $s1 != $arg || ($sstatus & 2) == 0
  quit 1
end
thbreak init_main
continue
printf "INIT: pid=%d, parent=%d, arg=%s\n", current->pid, current->parent->pid, (char *)$a0
if current->pid != 1 || current->parent->pid != 0 || $a0 != $arg
  quit 1
end
printf "LAB4 GDB ALL PASS\n"
detach
quit
