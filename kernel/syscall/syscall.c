#include <sys/syscall.h>
#define a7 17
#define a0 10
#define a1 11
#define a2 12
#define a3 13
#define a4 14


long (*syscall[NUM_SYSCALLS])();

void handle_syscall(regs_context_t *regs, uint64_t interrupt, uint64_t cause)
{
    /* TODO: [p2-task3] handle syscall exception */
    /**
     * HINT: call syscall function like syscall[fn](arg0, arg1, arg2),
     * and pay attention to the return value and sepc
     */
    regs->sepc += 4; /* when return from syscall, skip the "ecall" */
    regs->regs[10] = syscall[regs->regs[a7]](   
        regs->regs[a0], 
        regs->regs[a1], 
        regs->regs[a2], 
        regs->regs[a3],   
        regs->regs[a4]   
    );
}
