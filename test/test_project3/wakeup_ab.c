#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <assert.h>
#include <mailbox.h>

// 信箱名称（与A/B一致）
#define MBOX1 "deadlock-mbox1"
#define MBOX2 "deadlock-mbox2"

int main(int argc, char *argv[]) {
    assert(argc >= 1);
    // Parse own print position (default: line 0)
    int print_location = (argc == 1) ? 0 : atoi(argv[1]);
    sys_move_cursor(0, print_location);
    printf("[Wakeup] Started, starting Process A and B...");
    sys_sleep(1);

    // Construct command line arguments for A/B (only pass print position)
    char buf_a_loc[20], buf_b_loc[20];
    assert(itoa(print_location + 1, buf_a_loc, 20, 10) != -1);
    assert(itoa(print_location + 3, buf_b_loc, 20, 10) != -1);

    char *argv_a[] = {"process_a", buf_a_loc};
    char *argv_b[] = {"process_b", buf_b_loc};
    pid_t pid_a = sys_exec(argv_a[0], 2, argv_a);
    pid_t pid_b = sys_exec(argv_b[0], 2, argv_b);
    assert(pid_a != -1 && pid_b != -1 && "Failed to start Process A/B");

    sys_move_cursor(0, print_location);
    printf("[Wakeup] Process A (PID:%d) and B (PID:%d) started, waiting for natural deadlock...", pid_a, pid_b);
    sys_sleep(1);

    // Wait for child processes
    sys_waitpid(pid_a);
    sys_waitpid(pid_b);

    return 0;
}
