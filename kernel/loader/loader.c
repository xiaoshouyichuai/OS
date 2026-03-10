#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>
#include <os/mm.h>
void bios_putnum(int num) {
    char buf[20];
    int i = 0;
    if (num == 0) {
        bios_putchar('0');
        return;
    }
    while (num > 0) {
        buf[i++] = '0' + (num % 10);
        num /= 10;
    }
    while (i--) bios_putchar(buf[i]);
}

uint64_t load_task_img(char *taskname)
{
    /**
     * TODO:
     * 1. [p1-task3] load task from image via task id, and return its entrypoint
     * 2. [p1-task4] load task via task name, thus the arg should be 'char *taskname'
     */
    uint64_t entry_addr = 0;
    int task_found = 0;


    // 遍历任务数组，查找匹配的任务名
    for (int i = 0; i < TASK_MAXNUM; i++) {
        if (strcmp(tasks[i].taskname, taskname) == 0) {
            // 找到匹配的任务
            task_found = 1;


            entry_addr = TASK_MEM_BASE + TASK_SIZE * i;
            int sec = tasks[i].address / SECTOR_SIZE;
            int offset_in_sec = tasks[i].address % SECTOR_SIZE; // 308
            int number = NBYTES2SEC(tasks[i].size + offset_in_sec);
            bios_sd_read(TMP_MEM_BASE, number, sec);
            memcpy((uint8_t *)(uint64_t)(entry_addr), (uint8_t *)(uint64_t)(TMP_MEM_BASE + (tasks[i].address - sec*512)), number * 512); 
            break;
        }
    }

    if (!task_found) {
        bios_putstr("Error: Task '");
        bios_putstr(taskname);
        bios_putstr("' not found!\n\r");
    }
    return entry_addr;
}

uint64_t load_task(char *taskname, uintptr_t pgdir)
{
    /**
     * TODO:
     * 1. [p1-task3] load task from image via task id, and return its entrypoint
     * 2. [p1-task4] load task via task name, thus the arg should be 'char *taskname'
     */
    uint64_t entry_addr = 0;
    int task_found = 0;
    uint64_t init_addr, final_addr;

    // 遍历任务数组，查找匹配的任务名
    for (int i = 0; i < TASK_MAXNUM; i++) {
        if (strcmp(tasks[i].taskname, taskname) == 0) {
            // 找到匹配的任务
            task_found = 1;
            int sec = tasks[i].address / SECTOR_SIZE;
            int offset_in_sec = tasks[i].address % SECTOR_SIZE; // 308
            int number = NBYTES2SEC(tasks[i].size + offset_in_sec);
            bios_sd_read(pa2kva(TMP_MEM_BASE), number, sec);
            final_addr = USER_ENTRYPOINT + tasks[i].p_memsz;
            for(init_addr = USER_ENTRYPOINT; init_addr< final_addr; init_addr += PAGE_SIZE){
                alloc_page_helper(init_addr, pgdir);
            }
            entry_addr = alloc_page_helper(USER_ENTRYPOINT, pgdir);
            memcpy((uint8_t *)(uint64_t)(entry_addr), (uint8_t *)pa2kva((uint64_t)(TMP_MEM_BASE + (tasks[i].address - sec*512))), tasks[i].p_memsz); 
            return USER_ENTRYPOINT;
        }
    }
    
    if (!task_found) {
        bios_putstr("Error: Task '");
        bios_putstr(taskname);
        bios_putstr("' not found!\n\r");
    }
    return 0;
}