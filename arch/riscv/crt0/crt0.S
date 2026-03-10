#include <asm.h>


.section ".entry_function","ax"
ENTRY(_start)

    /* TODO: [p1-task3] setup C runtime environment for the user program */

    la t0, __bss_start         // bss起始地址
    la t1, __BSS_END__         // bss终止地址
clear_bss:
    bge t0, t1, bss_done
    sb zero, 0(t0)
    addi t0, t0, 1
    j clear_bss
bss_done:
    /* TODO: [p1-task3] enter main function */
    jal main

    /* TODO: [p1-task3] finish task and return to the kernel, replace this in p3-task2! */
    /************************************************************/
    /* TODO: [P3] call sys_exit */

    call sys_exit

    /************************************************************/
// while(1) loop, unreachable here
loop:
    wfi
    j loop

END(_start)
