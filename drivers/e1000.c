#include <e1000.h>
#include <type.h>
#include <os/string.h>
#include <os/time.h>
#include <assert.h>
#include <pgtable.h>

// E1000 Registers Base Pointer
volatile uint8_t *e1000;  // use virtual memory address

// E1000 Tx & Rx Descriptors
static struct e1000_tx_desc tx_desc_array[TXDESCS] __attribute__((aligned(16)));
static struct e1000_rx_desc rx_desc_array[RXDESCS] __attribute__((aligned(16)));

// E1000 Tx & Rx packet buffer
static char tx_pkt_buffer[TXDESCS][TX_PKT_SIZE];
static char rx_pkt_buffer[RXDESCS][RX_PKT_SIZE];

// Fixed Ethernet MAC Address of E1000
static const uint8_t enetaddr[6] = {0x00, 0x0a, 0x35, 0x00, 0x1e, 0x53};

/**
 * e1000_reset - Reset Tx and Rx Units; mask and clear all interrupts.
 **/
static void e1000_reset(void)
{
	/* Turn off the ethernet interface */
    e1000_write_reg(e1000, E1000_RCTL, 0);
    e1000_write_reg(e1000, E1000_TCTL, 0);

	/* Clear the transmit ring */
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);

	/* Clear the receive ring */
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, 0);

	/**
     * Delay to allow any outstanding PCI transactions to complete before
	 * resetting the device
	 */
    latency(1);

	/* Clear interrupt mask to stop board from generating interrupts */
    e1000_write_reg(e1000, E1000_IMC, 0xffffffff);

    /* Clear any pending interrupt events. */
    while (0 != e1000_read_reg(e1000, E1000_ICR)) ;
}

/**
 * e1000_configure_tx - Configure 8254x Transmit Unit after Reset
 **/
static void e1000_configure_tx(void)
{
    /* TODO: [p5-task1] Initialize tx descriptors */
    for (int i = 0; i < TXDESCS; i++) {
        tx_desc_array[i].addr = kva2pa((uintptr_t)tx_pkt_buffer[i]);
        tx_desc_array[i].length = 0;
        tx_desc_array[i].cmd = 0;
        tx_desc_array[i].status = E1000_TXD_STAT_DD; 
        tx_desc_array[i].css = 0;
        tx_desc_array[i].special = 0;
    }

    /* TODO: [p5-task1] Set up the Tx descriptor base address and length */
    uintptr_t tx_desc_pa = kva2pa((uintptr_t)tx_desc_array);
    
    e1000_write_reg(e1000, E1000_TDBAL, tx_desc_pa & 0xFFFFFFFF);
    e1000_write_reg(e1000, E1000_TDBAH, tx_desc_pa >> 32);
    e1000_write_reg(e1000, E1000_TDLEN, TXDESCS * sizeof(struct e1000_tx_desc));

    /* TODO: [p5-task1] Set up the HW Tx Head and Tail descriptor pointers */
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);

    /* TODO: [p5-task1] Program the Transmit Control Register */
    
    uint32_t tctl_val = 0;
    tctl_val |= (1 << 1);        // TCTL.EN: 开启发送
    tctl_val |= (1 << 3);        // TCTL.PSP: 填充短包
    tctl_val |= (0x10 << 4);     // TCTL.CT: 冲突阈值
    tctl_val |= (0x40 << 12);    // TCTL.COLD: 冲突距离
    
    e1000_write_reg(e1000, E1000_TCTL, tctl_val);
    local_flush_dcache();
}

/**
 * e1000_configure_rx - Configure 8254x Receive Unit after Reset
 **/
static void e1000_configure_rx(void)
{
    /* RA 寄存器组：低 4 字节在 RA[0]，高 2 字节在 RA[1] */
    uint32_t ral0 = (enetaddr[3] << 24)
                  | (enetaddr[2] << 16)
                  | (enetaddr[1] << 8)
                  |  enetaddr[0];

    uint32_t rah0 = E1000_RAH_AV
                  | (enetaddr[5] << 8)
                  |  enetaddr[4];

    e1000_write_reg_array(e1000, E1000_RA, 0, ral0);
    e1000_write_reg_array(e1000, E1000_RA, 1, rah0);

    for (int i = 0; i < RXDESCS; i++) {
        rx_desc_array[i].addr    = kva2pa((uintptr_t)rx_pkt_buffer[i]);
        rx_desc_array[i].length  = 0;
        rx_desc_array[i].csum    = 0;
        rx_desc_array[i].status  = 0;  
        rx_desc_array[i].errors  = 0;
        rx_desc_array[i].special = 0;
    }

    uint64_t rx_base_addr = kva2pa((uintptr_t)rx_desc_array);

    e1000_write_reg(e1000, E1000_RDBAL,
                    (uint32_t)(rx_base_addr & 0xFFFFFFFF));
    e1000_write_reg(e1000, E1000_RDBAH,
                    (uint32_t)(rx_base_addr >> 32));
    e1000_write_reg(e1000, E1000_RDLEN,
                    RXDESCS * sizeof(struct e1000_rx_desc));

    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, RXDESCS - 1);

    local_flush_dcache();
    e1000_write_reg(e1000, E1000_RCTL,
                    E1000_RCTL_EN |
                    E1000_RCTL_BAM );

    
    local_flush_dcache();

}

/**
 * e1000_init - Initialize e1000 device and descriptors
 **/
void e1000_init(void)
{
    /* Reset E1000 Tx & Rx Units; mask & clear all interrupts */
    e1000_reset();

    /* Configure E1000 Tx Unit */
    e1000_configure_tx();

    /* Configure E1000 Rx Unit */
    e1000_configure_rx();
}

/**
 * e1000_transmit - Transmit packet through e1000 net device
 * @param txpacket - The buffer address of packet to be transmitted
 * @param length - Length of this packet
 * @return - Number of bytes that are transmitted successfully
 **/
int e1000_transmit(void *txpacket, int length)
{
    /* TODO: [p5-task1] Transmit one packet from txpacket */
    
    uint32_t tail = e1000_read_reg(e1000, E1000_TDT);
    struct e1000_tx_desc *desc = &tx_desc_array[tail];
    uint32_t head = e1000_read_reg(e1000, E1000_TDH);
    uint32_t next_tail = (tail + 1) % TXDESCS;
    //这里通过人造send中断发现(desc->status & E1000_TXD_STAT_DD) == 0)好像会失效，导致不停block unblock，
    //可能dd未写回，故采用next_tail判断，抓包成功
    if (next_tail == head) {
        return -1;
    }
    
    //if((desc->status & E1000_TXD_STAT_DD) == 0) {
      //  return -1;
    //}
    desc->length = length > TX_PKT_SIZE ? TX_PKT_SIZE : length;
    memcpy(tx_pkt_buffer[tail], txpacket, desc->length);
    
    desc->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_RS | E1000_TXD_CMD_IFCS;
    
    desc->status = 0;
    local_flush_dcache();  
    e1000_write_reg(e1000, E1000_TDT, next_tail);
    return desc->length;
}
/**
 * e1000_poll - Receive packet through e1000 net device
 * @param rxbuffer - The address of buffer to store received packet
 * @return - Length of received packet
 **/

int e1000_poll(void *rxbuffer)
{
    /* TODO: [p5-task2] Receive one packet and put it into rxbuffer */
    //local_flush_dcache();
    int tail = (e1000_read_reg(e1000, E1000_RDT) + 1) % RXDESCS;
    if((rx_desc_array[tail].status & E1000_RXD_STAT_DD) == 0)
        return -1;
        
    // 进行数据拷贝
    int len = rx_desc_array[tail].length;
    if (len < 0)
        len = 0;
    if (len > RX_PKT_SIZE)
            len = RX_PKT_SIZE;
    memcpy((char*)rxbuffer, rx_pkt_buffer[tail], len);
    rx_desc_array[tail].status = 0; 
    rx_desc_array[tail].length = 0;
    local_flush_dcache();
    e1000_write_reg(e1000, E1000_RDT, tail);
    
    return len;
}