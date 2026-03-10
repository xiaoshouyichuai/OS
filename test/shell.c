/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *            Copyright (C) 2018 Institute of Computing Technology, CAS
 *               Author : Han Shukai (email : hanshukai@ict.ac.cn)
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *                  The shell acts as a task running in user mode.
 *       The main function is to make system calls through the user's output.
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this
 * software and associated documentation files (the "Software"), to deal in the Software
 * without restriction, including without limitation the rights to use, copy, modify,
 * merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * */

#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>
#include <ctype.h>
#include <kernel.h>

#define SHELL_BEGIN 20
#define MAX_INS_LENGTH 100
#define MAX_LEN 20
#define MAX_NUM 20


char buffer[MAX_INS_LENGTH];
char argv[MAX_NUM][MAX_LEN];
int ins_pos = 0;
int end;
int argc;


int parse_args(const char *buf)
{
    /* reset argv to empty */
    for (int k = 0; k < MAX_NUM; k++)
        argv[k][0] = 0;

    int count = 0;

    while (*buf) {

        /* skip blanks */
        while (isspace(*buf)) buf++;

        /* reached max argument count */
        if (count == MAX_NUM)
            break;

        /* copy one token */
        int p = 0;
        while (*buf && !isspace(*buf)) {
            if (p < MAX_LEN - 1)
                argv[count][p++] = *buf;
            buf++;
        }
        argv[count][p] = 0;   // terminate string
        count++;
    }

    return count;
}



/* handle built-in command: exec */
static void handle_exec(int argc)
{
    int need_wait = (strcmp(argv[argc-1], "&") != 0);
    int real_argc = argc - 1 - (need_wait ? 0 : 1);

    /* build argument list for child program */
    char *child_argv[MAX_LEN];
    for (int i = 1; i < argc - (need_wait ? 0 : 1); i++)
        child_argv[i - 1] = argv[i];

    pid_t child = sys_exec(argv[1], real_argc, child_argv);

    if (!child) {
        printf("Error: exec failed!\n");
        return;
    }
    if (child == -1) {
        printf("\n");
    }else{

        printf("Info: execute %s successfully, pid = %d\n", argv[1], child);
    }

    if (need_wait)
        sys_waitpid(child);
}



int main(void)
{
    /* print shell header */
    sys_move_cursor(0, SHELL_BEGIN);
    printf("------------------- COMMAND -------------------\n");
    printf("> root@UCAS_OS: ");

    int ch;                // input char
    ins_pos = 0;           // buffer insertion pos

    while (1)
    {
        while((ch = sys_getchar()) < 0);
        if (ch == '\r' || ch == '\n') {
            sys_write_ch('\n');
            sys_reflush();
            buffer[ins_pos] = '\0';
            ins_pos = 0;

        } else if (ch == 8 || ch == 127) {      // backspace
            if (ins_pos > 0) {
                sys_write_ch(ch);
                sys_reflush();
                buffer[--ins_pos] = 0;
            }
            continue;

        } else {    // normal printable char
            sys_write_ch(ch);
            sys_reflush();
            buffer[ins_pos++] = ch;
            continue;
        }

        argc = parse_args(buffer);

        if (argc == 1 && strcmp(argv[0], "ps") == 0) {
            sys_ps();
        }
        else if (strcmp(argv[0], "exec") == 0)
        {
            handle_exec(argc);
        }
        else if (strcmp(argv[0], "kill") == 0)
        {
            int kpid = my_atoi(argv[1]);
            if (sys_kill(kpid))
                printf("Info: kill process %d successfully.\n", kpid);
            else
                printf("Info: Cannot find process with pid %d!\n", kpid);
        }
        else if (argc == 1 && strcmp(argv[0], "clear") == 0)
        {
            sys_clear();
            sys_move_cursor(0, SHELL_BEGIN);
            printf("------------------- COMMAND -------------------\n");
        }
        else if(strcmp("taskset", argv[0])==0){
            int mode = 0, pid = 0, mask = 0;
            if(argc == 3){
                mask = my_atoi(argv[1]);
                if (mask < 1 || mask > 3) {
                    printf("Error: mask must be in [1, 3]\n");
                } else {
                    pid = sys_taskset(mode, mask, (void*)argv[2]);
                    printf("Info: Execute taskset successfully, pid = %d.\n", pid);
                }
            }
            else if(argc == 4 && strcmp(argv[1], "-p")==0){
                mode = 1;
                mask = my_atoi(argv[2]);
                if (mask < 1 || mask > 3) {
                    printf("Error: mask must be in [1, 3]\n");
                } else {
                    pid = my_atoi(argv[3]);
                    sys_taskset(mode, mask, (void*)((unsigned long)pid));
                    
                }
            }
           
            else{
                printf("Error: taskset command format error!");
            }
        }
        else if(strcmp(argv[0], "free") == 0){
            long free_mem = sys_free_mem();   // 假设返回字节数

            if(argc == 1){
                // ---- 普通模式 ----
                long free_pages = free_mem / 4096;
                printf("Free Pages: %ld pages\n", free_pages);
                printf("Free Memory: %ld bytes\n", free_mem);
            }
            else if(argc == 2 && strcmp(argv[1], "-h") == 0){
                // ---- 人性化显示模式 ----
                long mem = (long)free_mem;
                const char *unit = "B";

                if(mem > 1024)       { mem /= 1024; unit = "KB"; }
                if(mem > 1024)       { mem /= 1024; unit = "MB"; }
                if(mem > 1024)       { mem /= 1024; unit = "GB"; }
                printf("Free Memory: %ld %s\n", mem, unit);
            }
            else{
                printf("Usage: free [-h]\n");
            }
        }

        else if (strcmp(argv[0], "mkfs") == 0)
        {
            // mkfs 或 mkfs -f
            int force = 0;
            if (argc == 2 && strcmp(argv[1], "-f") == 0)
                force = 1;
            else if (argc != 1 && argc != 2)
            {
                printf("Usage: mkfs [-f]\n");
            }

            int ret = sys_mkfs(force);
            if (ret < 0) {
                printf("mkfs failed.\n");
            }
        }
        else if (argc == 1 && strcmp(argv[0], "statfs") == 0)
        {
            int ret = sys_statfs();
            if (ret < 0) printf("statfs failed.\n");
        }
        else if (strcmp(argv[0], "cd") == 0)
        {
            // cd 或 cd path；不带参数默认回到 /
            char *p = (argc >= 2) ? argv[1] : "/";
            int ret = sys_cd(p);
            if (ret < 0) printf("cd failed.\n");
        }
        else if (strcmp(argv[0], "mkdir") == 0)
        {
            if (argc != 2) {
                printf("Usage: mkdir <path>\n");
            }
            int ret = sys_mkdir(argv[1]);
            if (ret < 0) printf("mkdir failed.\n");
        }
        else if (strcmp(argv[0], "rmdir") == 0)
        {
            if (argc != 2) {
                printf("Usage: rmdir <path>\n");
            }
            int ret = sys_rmdir(argv[1]);
            if (ret < 0) printf("rmdir failed.\n");
        }
        else if (strcmp(argv[0], "ls") == 0)
        {
            // ls / ls path / ls -l / ls -l path
            char *p = 0;
            int option = 0;

            if (argc == 1) {
                // ls
                p = 0; option = 0;
            } else if (argc == 2) {
                if (strcmp(argv[1], "-l") == 0) {
                    option = 1; p = 0;
                } else {
                    option = 0; p = argv[1];
                }
            } else if (argc == 3) {
                if (strcmp(argv[1], "-l") == 0) {
                    option = 1; p = argv[2];
                } else {
                    printf("Usage: ls [-l] [path]\n");
                }
            } else {
                printf("Usage: ls [-l] [path]\n");
            }
            sys_ls(p, option);

        }
        else if (strcmp(argv[0], "touch") == 0)
        {
            if (argc != 2) {
                printf("Usage: touch <path>\n");
            } else {
                int fd = sys_open(argv[1], O_WRONLY);   // 不存在则创建
                if (fd < 0) {
                    printf("touch failed.\n");
                } else {
                    sys_close(fd);
                }
            }
        }
        else if (strcmp(argv[0], "cat") == 0)
        {
            if (argc != 2) {
                printf("Usage: cat <path>\n");
            } else {
                int fd = sys_open(argv[1], O_RDONLY);
                if (fd < 0) {
                    printf("cat failed: cannot open %s\n", argv[1]);
                } else {
                    char buf[128];
                    while (1) {
                        int n = sys_read(fd, buf, 127);
                        if (n < 0) {
                            printf("cat failed: read error\n");
                            break;
                        }
                        if (n == 0) break;   // EOF

                        buf[n] = '\0';
                        printf("%s", buf);   // 直接打印
                    }
                    printf("\n");
                    sys_close(fd);
                }
            }
        }
        else if (strcmp(argv[0], "rm") == 0)
        {
            if (argc != 2) {
                printf("Usage: rm <path>\n");
            } else {
                int ret = sys_rm(argv[1]);
                if (ret < 0) printf("rm failed.\n");
            }
        }

        else if (strcmp(argv[0], "ln") == 0) {
            if (argc != 3) printf("Usage: ln <src> <dst>\n");
            else {
                int ret = sys_ln(argv[1], argv[2]);   
                if (ret < 0) printf("ln failed.\n");
            }
        }


        else
        {
            printf("Error: Unknown command %s\n", buffer);
        }

        printf("> root@UCAS_OS: ");

        /************************************************************/
        // TODO [P6-task1]: mkfs, statfs, cd, mkdir, rmdir, ls

        // TODO [P6-task2]: touch, cat, ln, ls -l, rm
        /************************************************************/
    }

    return 0;
}
