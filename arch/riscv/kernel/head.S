/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * head.S - RISC-V kernel head file
 * 清空 BSS，设置栈，跳转到 main
 * Copyright (C) 2012 Regents of the University of California
 */

#include <asm.h>
#include <csr.h>

#define KERNEL_STACK 0xffffffc050500000  
#define KERNEL_STACK_S  0xffffffc050501000
.section ".entry_function","ax"
ENTRY(_start)

    csrw CSR_SIE, zero
    csrw CSR_SIP, zero
    li t0, SR_SUM
  csrs CSR_SSTATUS, t0
    csrr t0, CSR_MHARTID        # 效果：将当前核心的 HART ID 读取到临时寄存器 t0
    bnez t0, second_hart
    la t0, __bss_start             # bss 起始
    la t1, __BSS_END__             # bss 结束
clear_bss:
    bge t0, t1, bss_clean
    sb zero, 0(t0)                 # store 0
    addi t0, t0, 1
    j clear_bss
bss_clean:

    li sp, KERNEL_STACK

    /* -------------------------------
     * 4. 跳转到 C 语言 main
     * ------------------------------- */
    call main
second_hart:
    li sp, KERNEL_STACK_S
    call main
loop:
    wfi                      /* 等待中断，低功耗 */
    j loop

END(_start)
