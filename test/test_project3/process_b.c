#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <assert.h>
#include <mailbox.h>

// 公共宏定义（与A一致）
#define MBOX1 "deadlock-mbox1"       // B读、A发
#define MBOX2 "deadlock-mbox2"       // B发、A读
#define RECV_BUF_LEN MAX_MBOX_LENGTH // 接收缓冲区

// 初始化请求（与A一致）
static const char initReq[] = "clientInitReq";
static const int initReqLen = sizeof(initReq);

int mq_recv, mq_send; // 信箱句柄
int print_location;

int blocked;
int64_t send_bytes;
int64_t recv_bytes;
int64_t blockedCount;

// 消息发送封装（完全复用A的clientSendMsg）
static int clientSendMsg(int mq, const char *content, int length)
{
    char msgBuffer[MAX_MBOX_LENGTH] = {0};
    MsgHeader_t *header = (MsgHeader_t *)msgBuffer;
    char *_content = msgBuffer + sizeof(MsgHeader_t);

    header->length = length;
    header->checksum = adler32(content, length);
    header->sender = sys_getpid();

    for (int i = 0; i < length; ++i)
    {
        _content[i] = content[i];
    }

    return sys_mbox_send(mq, msgBuffer, length + sizeof(MsgHeader_t));
}

void recv_loop(int mq_recv, int print_location,
               int64_t *recv_bytes, int64_t *blockedCount)
{
    pid_t pid = sys_getpid();
    char recv_buf[RECV_BUF_LEN];
    MsgHeader_t header;
    // sys_move_cursor(0, print_location+4);
    // printf("                                                                                                                          ");
    // sys_move_cursor(0, print_location+4);
    // printf("[Process B(PID:%d)] Waiting to read message from mbox1... (Received: %ldB)",
    //        pid, *recv_bytes);
    *blockedCount += sys_mbox_recv(mq_recv, &header, sizeof(MsgHeader_t));
    *blockedCount += sys_mbox_recv(mq_recv, recv_buf, header.length);
    uint32_t checksum = adler32(recv_buf, header.length);
    if (checksum == header.checksum)
    {
        *recv_bytes += header.length;
    }
    // int recv_total_len = sys_mbox_recv(mq_recv, recv_buf, RECV_BUF_LEN);
    sys_move_cursor(0, print_location+4);
    printf("                                                                                                                          ");
    sys_move_cursor(0, print_location+4);
    printf("[Process B(PID:%d)] Rece message fr mbox1:(Length: %d, Total Rece: %ldB)",
           pid, header.length, *recv_bytes);
    sys_sleep(3);
}

void send_loop(int mq_send, int print_location,
               int64_t *send_bytes, int *blocked)
{
    pid_t pid = sys_getpid();
    int msg_len = (rand() % ((MAX_MBOX_LENGTH - sizeof(MsgHeader_t)) / 2)) + 1;
    char msg_buf[MAX_MBOX_LENGTH - sizeof(MsgHeader_t)] = {0};
    generateRandomString(msg_buf, msg_len);

    // 步骤3：向mbox2发送消息（信箱满时阻塞）
    int send_ret = clientSendMsg(mq_send, msg_buf, msg_len);
    if (send_ret == 1)
        (*blocked)++;
    *send_bytes += msg_len;
    sys_move_cursor(0, print_location);
    printf("                                                                                                                          ");
    // 更新状态
    sys_move_cursor(0, print_location);
    printf("[Process B(PID:%d)] Sent message to mbox2:(Length: %d, Total Sent: %ldB)",
           pid,  msg_len, *send_bytes);
    sys_sleep(3);
}

void receive_thread()
{
    extern int mq_recv, print_location;
    extern int64_t recv_bytes, blockedCount;
    while (1)
    {
        recv_loop(mq_recv, print_location, &recv_bytes, &blockedCount);
    }
}

void send_thread()
{
    extern int mq_send, print_location;
    extern int64_t send_bytes;
    extern int blocked;

    while (1)
    {
        send_loop(mq_send, print_location, &send_bytes, &blocked);
    }
}

int main(int argc, char *argv[])
{
    // 解析参数：仅接收打印位置
    assert(argc == 2 && "Parameter error: Print position must be provided");
    extern int print_location;
    print_location = atoi(argv[1]);
    pid_t pid = sys_getpid();
    sys_move_cursor(0, print_location);
    printf("                                                                                                                          ");
    // 固定打印位置
    sys_move_cursor(0, print_location);
    printf("[Process B(PID:%d)] Started (Print Line: %d)", pid, print_location);
    sys_sleep(1);

    // 1. 打开两个信箱（mbox1=读，mbox2=发）
    mq_recv = sys_mbox_open(MBOX1); // B从mbox1读
    mq_send = sys_mbox_open(MBOX2); // B向mbox2发
    assert(mq_recv != -1 && mq_send != -1 && "Mailbox open failed");
    sys_move_cursor(0, print_location);
    printf("                                                                                                                          ");
    sys_move_cursor(0, print_location);
    printf("[Process B(PID:%d)] Mailboxes opened: mbox1(read, handle:%d), mbox2(send, handle:%d)",
           pid, mq_recv, mq_send);
    sys_sleep(1);

    // 2. 发送初始化请求
    int send_ret = clientSendMsg(mq_send, initReq, initReqLen);
    sys_move_cursor(0, print_location);
    printf("                                                                                                                          ");
    sys_move_cursor(0, print_location);
    printf("[Process B(PID:%d)] Sent init request: %s (Length: %d, Blocked: %d)",
           pid, initReq, initReqLen, send_ret);
    sys_sleep(1);

    // 3. 初始化统计变量
    blocked = send_ret;
    send_bytes = initReqLen;
    recv_bytes = 0;
    blockedCount = 0;
    sys_t_create(receive_thread, 0, NULL);
    sys_t_create(send_thread, 0, NULL);

    // 主线程不用退出（等待）
    while (1)
    {
        sys_sleep(10000);
    }

    return 0;
}