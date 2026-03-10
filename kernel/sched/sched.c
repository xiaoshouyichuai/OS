#include <os/list.h>
#include <os/lock.h>
#include <os/sched.h>
#include <os/time.h>
#include <os/mm.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#include <os/string.h>
#include <os/kernel.h>
#include <os/smp.h>
#include <os/loader.h>
pcb_t pcb[NUM_MAX_TASK];
const ptr_t pid0_stack = INIT_KERNEL_STACK + PAGE_SIZE;
const ptr_t pid1_stack = INIT_KERNEL_STACK + 2 * PAGE_SIZE;

pcb_t pid0_pcb = {
    .pid = 0,
    .kernel_sp = (ptr_t)pid0_stack,
    .user_sp = (ptr_t)pid0_stack,
    .name = "pcb0",
    .pgdir = 0xffffffc051000000};
pcb_t pid1_pcb = {
    .pid = 0,
    .kernel_sp = (ptr_t)pid1_stack,
    .user_sp = (ptr_t)pid1_stack,
    .name = "pcb1",
    .pgdir = 0xffffffc051000000};
LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);
int global_stage = 0;
/* global process id */
pid_t process_id = 1;
pcb_t *find_pcb(list_node_t *node);
void list_del(list_node_t *node);
list_node_t *seek_ready_node();
void do_scheduler(void)
{
    // TODO: [p2-task3] Check sleep queue to wake up PCBs

    /************************************************************/
    // TODO: [p5-task3] Check send/recv queue to unblock PCBs
    /************************************************************/
    check_sleeping();
    // TODO: [p2-task1] Modify the current_running pointer.
    for (int i = 0; i < NUM_MAX_TASK; i++){
            pcb_t *p = &pcb[i];
            if (p->status == TASK_EXITED && p->is_free == 1)
            {
                free_all_pages(p);
                p->is_free = 0; 
            }
        }
    local_flush_tlb_all();
    local_flush_icache_all();
    pcb_t *prior_running = current_running;
    if (prior_running != &pid0_pcb && prior_running != &pid1_pcb)
    {
        prior_running->run_cpu_id = -1; // <--- [新增] 标记进程离开 CPU
    }
    if (current_running->pid != 0)
    {
        if (current_running->status == TASK_RUNNING)
        {
            current_running->status = TASK_READY;
            list_add_tail(&current_running->list, &ready_queue);
        }
            
    }
    list_node_t *tmp = seek_ready_node(); // 队头
    if ((tmp == &ready_queue) && (get_current_cpu_id() == 0))
    {
        current_running = &pid0_pcb; // CPU0 运行 idle
        switch_to(prior_running, current_running);
    }
    else if (tmp == &ready_queue)
    {
        current_running = &pid1_pcb; // CPU1  pid1
        switch_to(prior_running, current_running);
    }
    else
    {
        list_del(tmp);

        current_running = find_pcb(tmp);
        current_running->run_cpu_id = get_current_cpu_id();
        current_running->status = TASK_RUNNING;
        set_satp(SATP_MODE_SV39, current_running->pid, kva2pa(current_running->pgdir) >> NORMAL_PAGE_SHIFT);
        local_flush_tlb_all();
        local_flush_icache_all(); 
        switch_to(prior_running, current_running);
    }
}

list_node_t *seek_ready_node()
{
    list_node_t *p = ready_queue.next;
    pcb_t *tmp;
    // delete p from queue
    while (1)
    {
        if (p == &ready_queue)
            return p;
        tmp = find_pcb(p);
        if (tmp->cpu_mask & (1 << get_current_cpu_id()))
            break;
        p = p->next;
    }
    return p;
}
void do_sleep(uint32_t sleep_time)
{
    // TODO: [p2-task3] sleep(seconds)
    // NOTE: you can assume: 1 second = 1 `timebase` ticks
    // 1. block the current_running
    // 2. set the wake up time for the blocked task
    // 3. reschedule because the current_running is blocked.
    do_block(&current_running->list, &sleep_queue);
    current_running->wakeup_time = get_timer() + sleep_time;
    do_scheduler();
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    // TODO: [p2-task2] block the pcb task into the block queue
    pcb_t *tmp = find_pcb(pcb_node);
    tmp->status = TASK_BLOCKED;
    list_add_tail(pcb_node, queue);
}

void do_unblock(list_node_t *pcb_node)
{
    // TODO: [p2-task2] unblock the `pcb` from the block queue

    pcb_t *tmp = find_pcb(pcb_node);
    list_del(pcb_node);
    tmp->status = TASK_READY;

    list_add_tail(pcb_node, &ready_queue);
}

void list_add_tail(list_head *new, list_head *head)
{
    new->next = head;
    new->prev = head->prev;
    head->prev->next = new;
    head->prev = new;
}

pcb_t *find_pcb(list_node_t *node)
{
    for (int i = 0; i < NUM_MAX_TASK; i++)
    {
        if (node == &pcb[i].list)
            return &pcb[i];
    }
    return &pid0_pcb;
}

void list_del(list_node_t *node)
{
    if (!node)
        return;
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->prev = node->next = NULL;
}

pid_t do_exec(char *name, int argc, char *argv[])
{
    for (int i = 0; i < NUM_MAX_TASK; i++)
    {
        if (pcb[i].status == TASK_EXITED)
        {   
            uintptr_t pgdir = allocPage(1);
            *(uint64_t*)pgdir = 0;
            clear_pgdir(pgdir);
            // 共享kernel页表
            share_pgtable(pgdir, pa2kva(PGDIR_PA));
            uint64_t entry_point = load_task(name, pgdir);
            if (entry_point == 0){
                freePage(pgdir);
                return -1;
            }
            local_flush_icache_all();
            pcb[i].kernel_sp = (reg_t)(allocPage(1)+PAGE_SIZE);    //分配一页
            uint64_t user_sp = alloc_page_helper(USER_STACK_ADDR, pgdir) + PAGE_SIZE;
            pcb[i].user_sp = (reg_t)(USER_STACK_ADDR+PAGE_SIZE);   
            pcb[i].pid = i + 1;
            pcb[i].status = TASK_READY;
            pcb[i].cursor_x = 0;
            pcb[i].cursor_y = 0;
            pcb[i].is_free = 0;
            pcb[i].pgdir = pgdir;
            pcb[i].wait_list.prev = pcb[i].wait_list.next = &pcb[i].wait_list;
            pcb[i].list.prev = pcb[i].list.next = NULL;
            pcb[i].cpu_mask = current_running->cpu_mask;
            pcb[i].parent = 0;
            strcpy(pcb[i].name, name);
            pcb[i].has_thread = 0;
            uint64_t sp_origin = user_sp;
            // 参数搬到用户栈
            user_sp -= sizeof(char*) * argc;
            char **argv_ptr;
            argv_ptr = (char **)user_sp;

            for (int j = argc - 1; j >= 0; j--)
            {
                int len = strlen(argv[j]) + 1;
                user_sp -= len;
                argv_ptr[j] = (char *)(pcb[i].user_sp-(sp_origin-user_sp));
                strcpy((char *)user_sp, argv[j]);
            }

            user_sp = (reg_t)ROUNDDOWN(user_sp, 16);
            argv_ptr = (char**)(pcb[i].user_sp-(sizeof(char*) * argc));
            pcb[i].user_sp -= (sp_origin - user_sp);

            init_pcb_stack(
                pcb[i].kernel_sp,
                pcb[i].user_sp,
                entry_point,
                &pcb[i],
                argc,
                argv_ptr);

            list_add_tail(&pcb[i].list, &ready_queue);
            return pcb[i].pid;
        }
    }

    return -1;
}

void do_release_barrier(pcb_t *p)
{
    for (int i = 0; i < BARRIER_NUM; i++)
    {
        barrier_t *b = &barriers[i];

        if (b->key == -1)
            continue; // 无效 barrier

        int found = 0;

        for (int j = 0; j < 10; j++)
        {
            if (b->participants[j] == p->pid)
            {
                b->participants[j] = 0;
                found = 1;
            }
        }

        if (found)
        {
            int empty = 1;
            for (int j = 0; j < 10; j++)
            {
                if (b->participants[j] != 0)
                {
                    empty = 0;
                    break;
                }
            }
            // 全 0 就销毁 barrier
            if (empty)
            {
                do_barrier_destroy(i);
            }
        }
    }
}



void do_release(pcb_t *p)
{
    if (p->run_cpu_id == -1)
    {
        list_del(&p->list);
       
    }
    list_node_t *head = &p->wait_list;
    list_node_t *node = head->next;
    
    while (node != head)
    {
        list_node_t *next = node->next;
        do_unblock(node); // 唤醒
        node = next;
    }
   
    for (int i = 0; i < LOCK_NUM; i++)
    {
        if (mlocks[i].pid == p->pid)
        {
            do_mutex_lock_release(i);
        }
    }

}

void do_exit(void)
{
    
    set_satp(SATP_MODE_SV39, 0, PGDIR_PA >> NORMAL_PAGE_SHIFT);
    local_flush_tlb_all();
    current_running->status = TASK_EXITED;
    do_release(current_running);
    local_flush_tlb_all();
    current_running->is_free = 1;
    do_scheduler();
}


int do_kill(pid_t pid)
{
    
    for (int i = 0; i < NUM_MAX_TASK; i++)
    {
        if (pcb[i].status != TASK_EXITED && pcb[i].pid == pid)
        {
            if(pcb[i].has_thread){
                for(int i = 0; i < NUM_MAX_TASK; i++){
                    if (pcb[i].status == TASK_EXITED)
                        continue;
                    if(pcb[i].parent == pid){
                        do_kill(pcb[i].pid);
                    }
                }
            }
            pcb[i].status = TASK_EXITED;
            do_release(&pcb[i]);
            pcb[i].is_free = 1;

            return 1;
        }
    }
    return 0;
}

int do_waitpid(pid_t pid)
{
    for (int i = 0; i < NUM_MAX_TASK; i++)
    {
        if (pcb[i].pid == pid)
        {
            if (pcb[i].status != TASK_EXITED)
            {
                do_block(&(current_running->list), &(pcb[i].wait_list));
                do_scheduler();
                return pid;
            }
        }
    }
    return 0;
}

void do_process_show()
{
    screen_write("[Process table]:\n");

    for (int idx = 0; idx < NUM_MAX_TASK; idx++)
    {
        if (pcb[idx].status == TASK_EXITED)
        {
            continue;
        }
        const char *status_str  = "UNKNOWN";
        if (pcb[idx].status == TASK_BLOCKED)
        {
            status_str = "BLOCKED";
        }
        else if (pcb[idx].status == TASK_RUNNING)
        {
            status_str = "RUNNING";
        }
        else if (pcb[idx].status == TASK_READY)
        {
            status_str = "READY";
        }

        if (strcmp(status_str, "RUNNING") == 0)
            printk("[%d] PID : %d  STATUS : %s mask: 0x%x Running on core %d\n", idx, pcb[idx].pid, status_str, pcb[idx].cpu_mask, pcb[idx].run_cpu_id);
        else
            printk("[%d] PID : %d  STATUS : %s mask: 0x%x\n", idx, pcb[idx].pid, status_str, pcb[idx].cpu_mask);
    }
}

pid_t do_getpid()
{
    return current_running->pid;
}
//TASK4
pid_t do_taskset(int mode, int mask, void *pid_name)
{
    int pid = (int)(pid_name);
    if (mode)
    {
        for (int i = 0; i < NUM_MAX_TASK; i++)
        {
            if (pcb[i].status != TASK_EXITED && pcb[i].pid == pid)
            {
                pcb[i].cpu_mask = mask;
                printk("Info: Excute taskset successfully.\n");
                return pid;
            }
        }
        printk("Fail to find task\n");
        return 0;
    }
    else
    {
        char *name = (char *)pid_name;
        pid = do_exec(name, 1, &name);
        for (int i = 0; i < NUM_MAX_TASK; i++)
        {
            if (pcb[i].status != TASK_EXITED && pcb[i].pid == pid)
                pcb[i].cpu_mask = mask;
        }
        return pid;
    }
}


//TASK5
/*pid_t do_t_create(void (*thread_entry)(), int argc, char *argv[])
{
    for (int i = 0; i < NUM_MAX_TASK; i++)
    {
        if (pcb[i].status == TASK_EXITED)
        {   
            uint64_t entry_point = (uint64_t)thread_entry;
            pcb[i].kernel_sp = (reg_t)(allocKernelPage(1) + PAGE_SIZE);
            pcb[i].user_sp = (reg_t)(allocUserPage(1) + PAGE_SIZE);
            uint64_t user_sp = pcb[i].user_sp;
            pcb[i].pid = i + 1;
            pcb[i].status = TASK_READY;
            pcb[i].cursor_x = 0;
            pcb[i].cursor_y = 0;
            pcb[i].wait_list.prev = pcb[i].wait_list.next = &pcb[i].wait_list;
            pcb[i].list.prev = pcb[i].list.next = NULL;
            pcb[i].cpu_mask = current_running->cpu_mask;
            pcb[i].parent = current_running->pid;
            strcpy(pcb[i].name, "thread");
            pcb[i].has_thread = 0;
            current_running->has_thread = 1;
            char **argv_ptr;
            user_sp -= sizeof(char *) * argc;
            argv_ptr = (char **)user_sp;

            for (int j = argc - 1; j >= 0; j--)
            {
                int len = strlen(argv[j]) + 1;
                user_sp -= len;
                argv_ptr[j] = (char *)user_sp;
                strcpy((char *)user_sp, argv[j]);
            }

            pcb[i].user_sp = (reg_t)ROUNDDOWN(user_sp, 128);

            init_pcb_stack(
                pcb[i].kernel_sp,
                pcb[i].user_sp,
                entry_point,
                &pcb[i],
                argc,
                argv_ptr);

            list_add_tail(&pcb[i].list, &ready_queue);
            return pcb[i].pid;
        }
    }

    return -1;
}*/