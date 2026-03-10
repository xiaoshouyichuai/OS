#include <asm/biosdef.h>
#include <csr.h>
// 常量定义（实验约定好的内存布局）
.equ os_size_loc,       0x502001fc   // 存放 kernel 大小的内存地址 (由 createimage 写入, 单位: 扇区)
.equ kernel,            0x50202000   // kernel 加载到内存的起始地址
.equ bios_func_entry,   0x50150000   // BIOS API 的统一入口地址
.equ app_addr,          0x502001f4


.text
.global main

main:
	// fence on all memory and I/O
	fence
    // a0 is mhartid
	bnez a0, secondary

    // [p1-task1] 调用 BIOS 打印字符串
    la   a0, msg          // 参数1: 字符串地址
    li   a7, BIOS_PUTSTR  // a7 = BIOS_PUTSTR (9)
    jal  bios_func_entry  // 调用 BIOS 打印

    // [p1-task2] 从 SD 卡读取 kernel
    // kernel 从 SD 的第 1 扇区开始
    // 大小存放在 os_size_loc (单位: 扇区数)
    la   t0, os_size_loc  // t0 = os_size_loc 地址
    lh   a1, 0(t0)        // a1 = kernel 大小 (单位: 扇区)

    la   a0, kernel       // a0 = 内存加载地址
    li   a2, 1            // a2 = 起始扇区号 (1 = 第二个扇区, 因为第0扇区是bootloader)
    li   a7, 11  // BIOS 接口: 读 SD
    jal  bios_func_entry  // 调用 BIOS: 将 kernel 读入内存

 
    // TODO: [p1-task4] load task-related arguments and pass them to kernel
	//la t1, app_addr	
	//lw a0, (t1)		// pass the location for task info as parameter 1
	//lw a1, 4(t1)	// pass the size as parameter 2

    // [p1-task2] 跳转进入 kernel
    jal  kernel           // 跳转到 kernel (修改 ra)


	/************************************************************/
secondary:
	/* TODO [P3-task3]: 
	 * 1. Mask all interrupts
	 * 2. let stvec pointer to kernel_main
	 * 3. enable software interrupt for ipi
	 */
	csrw 	CSR_SIE, zero				# 清空S模式中断使能寄存器，暂时屏蔽所有S模式中断
	li    	t0, SR_SIE
  	csrs  	CSR_SSTATUS, t0			# 使能全局中断

	la		t0, kernel
	csrw	CSR_STVEC, t0			# 设置S模式中断向量表基地址为kernel（中断触发后跳这）

	li		t0, SIE_SSIE
	csrs	CSR_SIE, t0		 # 单独启用S模式软件中断


wait_for_wakeup:
	wfi
	j wait_for_wakeup

	/************************************************************/
// while(1) --> stop here
stop:
    j stop
    nop

// 数据区
.data
msg: .string "It's wangheyu's bootloader...\n\r"
