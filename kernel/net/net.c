#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <printk.h>
static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);

int do_net_send(void *txpacket, int length)
{
    for (;;) {
        int ret = e1000_transmit(txpacket, length);
        if (ret >= 0) return ret;
        e1000_write_reg(e1000, E1000_IMS, E1000_IMS_TXQE);
        local_flush_dcache();
        do_block(&current_running->list, &send_block_queue);
        do_scheduler();
    }
}


int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens)
{
    // 先清零，保证用户态不会打印旧长度/旧数据
    for (int k = 0; k < pkt_num; k++) pkt_lens[k] = 0;
    int bytes_recv = 0;
    uint8_t *buf_ptr = (uint8_t *)rxbuffer;

    for (int pkt_idx = 0; pkt_idx < pkt_num; pkt_idx++) {
        int pkt_len;

        for (;;) {
            pkt_len = e1000_poll(buf_ptr);
            if (pkt_len >= 0)
                break;
            e1000_write_reg(e1000, E1000_IMS, E1000_IMS_RXDMT0);
            local_flush_dcache();
            do_block(&current_running->list, &recv_block_queue);
            do_scheduler();
        }
        pkt_lens[pkt_idx] = pkt_len;
        buf_ptr += pkt_len;
        bytes_recv += pkt_len;
    }
    return bytes_recv;
}


void net_handle_irq(void)
{
    // TODO: [p5-task4] Handle interrupts from network device
    local_flush_dcache();
    uint32_t icr = e1000_read_reg(e1000, E1000_ICR);
    if (icr & E1000_ICR_TXQE){
        list_node_t *head = &send_block_queue;
        list_node_t *node = head->next;
        while (node != head)
        {
            list_node_t *next = node->next;
            do_unblock(node); 
            node = next;
        } 
        e1000_write_reg(e1000, E1000_IMC, E1000_IMC_TXQE);
        local_flush_dcache();
    }
    if (icr & E1000_ICR_RXDMT0){
        list_node_t *head = &recv_block_queue;
        list_node_t *node = head->next;
    
        while (node != head)
        {
            list_node_t *next = node->next;
            do_unblock(node); 
            node = next;
        } 
        e1000_write_reg(e1000, E1000_IMC, E1000_IMC_RXDMT0);
        local_flush_dcache();
    }
}