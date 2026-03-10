#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <assert.h>
#include <unistd.h>

int main() {
    srand(clock());

    // 指定5个虚拟地址
    uintptr_t va[8] = {0x3000000, 0x3001000, 0x3002000, 0x3003000, 0x3004000, 0x4005000, 0x3006000, 0x3007000};
    long val[8];

    printf("------ Writing random values to 8 pages ------\n");
    for (int i = 0; i < 8; i++) {
        val[i] = rand();
        *(long*)va[i] = val[i];  // 写入触发 page fault
        printf("Write 0x%lx -> VA 0x%lx\n", val[i], va[i]);
        //sys_sleep(5);
    }

    printf("------ Verifying values ------\n");
    for (int i = 0; i < 3; i++) {
        //sys_sleep(5);
        long read_val = *(long*)va[i];  // 读出触发 page fault
        printf("Read VA 0x%lx -> 0x%lx\n", va[i], read_val);
        if (read_val != val[i]) {
            printf("Error! Expected 0x%lx but got 0x%lx\n", val[i], read_val);
            
        }
    }
    for (int i = 7; i > 2; i--) {
        //sys_sleep(5);
        long read_val = *(long*)va[i];  // 读出触发 page fault
        printf("Read VA 0x%lx -> 0x%lx\n", va[i], read_val);
        if (read_val != val[i]) {
            printf("Error! Expected 0x%lx but got 0x%lx\n", val[i], read_val);
            return 1;
        }
    }

    printf("All values verified successfully! Swap works.\n");
    return 0;
}
