#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>
#include <os/string.h>
#include <os/irq.h>
#include <screen.h>
mutex_lock_t mlocks[LOCK_NUM];

barrier_t barriers[BARRIER_NUM];
condition_t conds[CONDITION_NUM];
mailbox_t mboxes[MBOX_NUM];
mailbox_t mbox[MBOX_NUM];
void init_locks(void)
{
    // TODO: [p2-task2] initialize mlocks
    for (int i = 0; i < LOCK_NUM; i++)
    {
        mlocks[i].lock.status = UNLOCKED;
        mlocks[i].key = -1;
        mlocks[i].block_queue.prev = &mlocks[i].block_queue;
        mlocks[i].block_queue.next = &mlocks[i].block_queue;
    }
}

void spin_lock_init(spin_lock_t *lock)
{
    lock->status = UNLOCKED;
}

int spin_lock_try_acquire(spin_lock_t *lock)
{
    uint32_t lo_ck = (atomic_swap(LOCKED, (ptr_t)&lock->status));
    if (lo_ck == UNLOCKED)
    {
        //asm volatile("fence r,rw" ::: "memory");
        return 1; // acquire success
    }

    return 0; // acquire fail
    //return (atomic_swap(LOCKED, (ptr_t)&lock->status)==UNLOCKED);
}

void spin_lock_acquire(spin_lock_t *lock)
{
    while (!spin_lock_try_acquire(lock))
    {
    }
}

void spin_lock_release(spin_lock_t *lock)
{
    // TODO: [p2-task2] release spin lock
    lock->status = UNLOCKED;
}

int do_mutex_lock_init(int key)
{
    // TODO: [p2-task2] initialize mutex lock
    for (int i = 0; i < LOCK_NUM; i++)
    {
        if (mlocks[i].key == key)
        {
            return i;
        }
    }
    for (int i = 0; i < LOCK_NUM; i++)
    {
        if (mlocks[i].key == -1)
        {
            mlocks[i].key = key;
            return i;
        }
    }
    return -1;
}

void do_mutex_lock_acquire(int mlock_idx)
{
    // TODO: [p2-task2] acquire mutex lock
    if (mlocks[mlock_idx].key == -1)
    {
        return;
    }
    if (spin_lock_try_acquire(&mlocks[mlock_idx].lock))
    {
        mlocks[mlock_idx].pid = current_running->pid;
        return;
    }
    do_block(&current_running->list, &mlocks[mlock_idx].block_queue);
    do_scheduler();
}
int list_empty_1(list_node_t *head)
{
    return head->next == head;
}
void do_mutex_lock_release(int mlock_idx)
{
    if (mlocks[mlock_idx].key == -1)
    {
        return;
    }

    list_node_t *q = &mlocks[mlock_idx].block_queue;

    while (!list_empty_1(q))
    {
        list_node_t *p = q->next;
        pcb_t *target = find_pcb(p);

        if (target->status != TASK_EXITED)
        {
            mlocks[mlock_idx].pid = target->pid;
            do_unblock(p);
            return;
        }
        else
        {
            list_del(p);
        }
    }

    mlocks[mlock_idx].pid = -1;
    spin_lock_release(&mlocks[mlock_idx].lock);
    mlocks[mlock_idx].key = -1;
}

void init_barriers(void)
{
    for (int i = 0; i < BARRIER_NUM; i++)
    {
        barriers[i].key = -1;
        barriers[i].goal = 0;
        barriers[i].cur = 0;
        barriers[i].wait_queue.next = &barriers[i].wait_queue;
        barriers[i].wait_queue.prev = &barriers[i].wait_queue;
        for (int j = 0; j < 10; j++)
            barriers[i].participants[j] = 0;
    }
}

int do_barrier_init(int key, int goal)
{
    // 已存在此 key 的 barrier，则直接返回 index
    for (int i = 0; i < BARRIER_NUM; i++)
    {
        if (barriers[i].key == key)
            return i;
    }

    // 查找空位
    for (int i = 0; i < BARRIER_NUM; i++)
    {
        if (barriers[i].key == -1)
        {
            barriers[i].key = key;
            barriers[i].goal = goal;
            barriers[i].cur = 0;
            for (int j = 0; j < 10; j++)
                barriers[i].participants[j] = 0;
            barriers[i].participants[0] = current_running->pid;
            barriers[i].wait_queue.next = &barriers[i].wait_queue;
            barriers[i].wait_queue.prev = &barriers[i].wait_queue;
            return i;
        }
    }

    return -1; // 没有空 barrier
}

void do_barrier_wait(int bar_idx)
{
    barrier_t *b = &barriers[bar_idx];
    for (int i = 0; i < 10; i++)
    {
        if (b->participants[i] == current_running->pid)
            break; // 已存在
        if (b->participants[i] == 0)
        { // 空位
            b->participants[i] = current_running->pid;
            break;
        }
    }

    // 当前到达数 +1
    b->cur++;
    // 未达到目标：阻塞
    if (b->cur < b->goal)
    {
        do_block(&current_running->list, &b->wait_queue);
        do_scheduler();
    }
    else
    {
        // 所有人都到达：广播唤醒
        list_node_t *p = b->wait_queue.next;
        while (p != &b->wait_queue)
        {
            list_node_t *next = p->next;
            do_unblock(p);
            p = next;
        }

        // 重置计数器，进入下一轮
        b->cur = 0;
    }
}

void do_barrier_destroy(int bar_idx)
{
    barrier_t *b = &barriers[bar_idx];

    // 唤醒所有还在等待的任务
    list_node_t *p = b->wait_queue.next;
    while (p != &b->wait_queue)
    {
        list_node_t *next = p->next;
        do_unblock(p);
        p = next;
    }

    // 清空自身
    b->key = -1;
    b->goal = 0;
    b->cur = 0;
    b->wait_queue.next = &b->wait_queue;
    b->wait_queue.prev = &b->wait_queue;
    for (int j = 0; j < 10; j++)
        b->participants[j] = 0;
}

void init_conditions(void)
{
    for (int i = 0; i < CONDITION_NUM; i++)
    {
        conds[i].key = -1; // 标记为空

        conds[i].wait_queue.next = &conds[i].wait_queue;
        conds[i].wait_queue.prev = &conds[i].wait_queue;
        for (int j = 0; j < 10; j++)
            conds[i].participants[j] = 0;
    }
}

int do_condition_init(int key)
{
    // 如果已有相同 key 的 condition，返回它
    for (int i = 0; i < CONDITION_NUM; i++)
    {
        if (conds[i].key == key)
            return i;
    }

    // 否则寻找空槽位
    for (int i = 0; i < CONDITION_NUM; i++)
    {
        if (conds[i].key == -1)
        {
            conds[i].key = key;
            for (int j = 0; j < 10; j++)
                conds[i].participants[j] = 0;
            conds[i].participants[0] = current_running->pid;
            conds[i].wait_queue.next = &conds[i].wait_queue;
            conds[i].wait_queue.prev = &conds[i].wait_queue;

            return i;
        }
    }

    return -1; // 已满
}
void do_condition_wait(int cond_idx, int mutex_idx)
{

    condition_t *c = &conds[cond_idx];
    for (int i = 0; i < 10; i++)
    {
        if (c->participants[i] == current_running->pid)
            break; // 已存在
        if (c->participants[i] == 0)
        { // 空位
            c->participants[i] = current_running->pid;
            break;
        }
    }
    // 1. 释放 mutex（必须）
    do_mutex_lock_release(mutex_idx);

    // 2. 阻塞当前线程到 condition 队列
    do_block(&current_running->list, &c->wait_queue);

    // 3. 调度
    do_scheduler();

    // 4. 醒来后重新获取 mutex（POSIX 语义必须）
    do_mutex_lock_acquire(mutex_idx);
}
void do_condition_signal(int cond_idx)
{
    condition_t *c = &conds[cond_idx];

    list_node_t *p = c->wait_queue.next;

    if (p != &c->wait_queue) // 队列非空
    {
        do_unblock(p);
    }
}
void do_condition_broadcast(int cond_idx)
{
    condition_t *c = &conds[cond_idx];

    list_node_t *p = c->wait_queue.next;
    while (p != &c->wait_queue)
    {
        list_node_t *next = p->next;
        do_unblock(p);
        p = next;
    }
}
void do_condition_destroy(int cond_idx)
{
    do_condition_broadcast(cond_idx);
    condition_t *c = &conds[cond_idx];
    // 重置自身
    c->key = -1;
    c->wait_queue.next = &c->wait_queue;
    c->wait_queue.prev = &c->wait_queue;
    for (int j = 0; j < 10; j++)
        c->participants[j] = 0;
}

void init_mbox()
{
    for (int i = 0; i < MBOX_NUM; i++)
    {
        mboxes[i].used = 0;
        mboxes[i].key = -1;
        mboxes[i].name[0] = '\0';

        mboxes[i].head = mboxes[i].tail = 0;
        mboxes[i].size = 0;
        mboxes[i].max_size = sizeof(mboxes[i].buffer);
        mboxes[i].sending = 0;
        mboxes[i].mutex = do_mutex_lock_init(10);    // 创建 mutex
        mboxes[i].send_cond = do_condition_init(15); // 创建条件变量
        mboxes[i].recv_cond = do_condition_init(16);
        for (int j = 0; j < 10; j++)
            mboxes[i].participants[j] = 0;
    }
}
int do_mbox_open(char *name)
{
    // 先查找是否已有同名
    for (int i = 0; i < MBOX_NUM; i++)
    {
        if (mboxes[i].used && strcmp(mboxes[i].name, name) == 0)
            return i;
    }

    // 找空位创建
    for (int i = 0; i < MBOX_NUM; i++)
    {
        if (!mboxes[i].used)
        {   for (int j = 0; j < 10; j++)
                mboxes[i].participants[j] = 0;
            mboxes[i].used = 1;
            strcpy(mboxes[i].name, name);
            mboxes[i].head = mboxes[i].tail = mboxes[i].size = 0;
            return i;
        }
    }

    return -1; // 没地方了
}
int do_mbox_send(int mbox_idx, void *msg, int msg_length)
{
    mailbox_t *m = &mboxes[mbox_idx];
    for (int i = 0; i < 10; i++)
    {
        if (m->participants[i] == current_running->pid)
            break; // 已存在
        if (m->participants[i] == 0)
        { // 空位
            m->participants[i] = current_running->pid;
            break;
        }
    }
    do_mutex_lock_acquire(m->mutex);
    while (m->sending)
    {
        do_condition_wait(m->send_cond, m->mutex);
    }
    m->sending = 1;
    current_running->status = TASK_RUNNING; // 确保正在运行

    for (int i = 0; i < msg_length; i++)
    {
        // 若邮箱满，阻塞发送者
        while (m->size >= m->max_size)
        {

            do_condition_wait(m->send_cond, m->mutex);
        }

        // 写入一个字节
        m->buffer[m->tail] = ((char *)msg)[i];
        m->tail = (m->tail + 1) % sizeof(m->buffer);
        m->size++;

        do_condition_signal(m->recv_cond);
    }
    m->sending = 0;
    do_condition_signal(m->recv_cond);
    do_mutex_lock_release(m->mutex);
    return msg_length;
}

int do_mbox_recv(int mbox_idx, void *msg, int msg_length)
{
    mailbox_t *m = &mboxes[mbox_idx];
    for (int i = 0; i < 10; i++)
    {
        if (m->participants[i] == current_running->pid)
            break; // 已存在
        if (m->participants[i] == 0)
        { // 空位
            m->participants[i] = current_running->pid;
            break;
        }
    }
    do_mutex_lock_acquire(m->mutex);

    for (int i = 0; i < msg_length; i++)
    {
        // 若邮箱为空，阻塞接受者
        while (m->size == 0)
        {
            do_condition_wait(m->recv_cond, m->mutex);
        }

        // 读取一个字节
        ((char *)msg)[i] = m->buffer[m->head];
        m->head = (m->head + 1) % sizeof(m->buffer);
        m->size--;

        // 若有 sender 等待空间，则唤醒一个
        do_condition_signal(m->send_cond);
    }
    do_mutex_lock_release(m->mutex);
    return msg_length;
}

void do_mbox_close(int mbox_idx)
{
    mailbox_t *m = &mboxes[mbox_idx];

    // 清空阻塞队列
    do_condition_broadcast(m->send_cond);
    do_condition_broadcast(m->recv_cond);

    m->used = 0;
    m->key = -1;
    m->name[0] = '\0';
    m->size = 0;
    m->head = m->tail = 0;
    m->mutex = do_mutex_lock_init(10);    // 创建 mutex
    m->send_cond = do_condition_init(15); // 创建条件变量
    m->recv_cond = do_condition_init(16);
    for (int j = 0; j < 10; j++)
        m->participants[j] = 0;
}
