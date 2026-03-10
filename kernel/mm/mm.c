#include <os/mm.h>
#include <os/sched.h>
#include <os/string.h>
#include <assert.h>
#include <os/task.h>
#include <os/kernel.h>
// NOTE: A/C-core
static ptr_t kernMemCurr = FREEMEM_KERNEL;

#define BITMAP_BYTE(addr) \
    (((addr - KERNELMEM_START) / PAGE_SIZE) / 8)

#define BITMAP_BIT(addr) \
    (((addr - KERNELMEM_START) / PAGE_SIZE) % 8)
#define TOTAL_PAGES 65536         // 总共 1024 页（即 256MB 内存）
#define KERNELMEM_START 0xffffffc050000000lu
#define KERNELMEM_END 0xffffffc060000000lu
#define MAX_SWAP_SECTORS 131072
#define BITMAP_BYTEe(sec)  ((sec) / 8)
#define BITMAP_BITe(sec)   ((sec) % 8)
static uint8_t swap_sector_bitmap[MAX_SWAP_SECTORS / 8]= {0};
static uint64_t page_mem_bitmap[TOTAL_PAGES / 64];

alloc_mem_t  alloc_mem[KERN_PAGE_MAX_NUM];
alloc_info_t alloc_info[USER_PAGE_MAX_NUM];
int pgdir_id;
int page_count;  
int start = BITMAP_BYTE(FREEMEM_KERNEL);
int end   = BITMAP_BYTE(KERNELMEM_END);
int swap_clock = 0;   // FIFO 队头指针
int mem_swap_count = 0;
bool mem_full()
{
    for (int i = start; i < end; i++) {
        if (page_mem_bitmap[i] != 0xff)
            return false;
    }
    return true;
}
int get_pgdir_id(uintptr_t pgdir){
    for(int i=0; i<NUM_MAX_TASK; i++){
        if(pgdir==pcb[i].pgdir)
            return i;
    }
}

void free_swap_sector(int sec) {
    if (sec < 0 || sec >= MAX_SWAP_SECTORS) return; // 越界检查
    swap_sector_bitmap[BITMAP_BYTEe(sec)] &= ~(1 << BITMAP_BITe(sec));
}
int alloc_swap_sector_circular() {
    int sec = image_end_sec;
    int start_sec = image_end_sec;

    do {
        if(!(swap_sector_bitmap[BITMAP_BYTEe(sec)] & (1 << BITMAP_BITe(sec)))){
            // 找到空闲扇区，标记为占用
            swap_sector_bitmap[BITMAP_BYTEe(sec)] |= (1 << BITMAP_BITe(sec));
            image_end_sec = (sec + PAGE_SIZE/SECTOR_SIZE) % MAX_SWAP_SECTORS;
            return sec;
        }

        sec = (sec + PAGE_SIZE/SECTOR_SIZE) % MAX_SWAP_SECTORS;
    } while(sec != start_sec);

    return -1; // 没有可用扇区
}

static inline int bitmap_get(size_t idx) {
    size_t word = idx >> 6;
    int bit = idx & 63;
    return (page_mem_bitmap[word] >> bit) & 1;
}

// ptr_t allocPage(int numPage)
// {
//     ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
//     do{
//         ret = ROUND(kernMemCurr, PAGE_SIZE);
//         kernMemCurr = ret + numPage * PAGE_SIZE;
//     }while(page_mem_bitmap[BITMAP_BYTE(ret)] & (1<<(BITMAP_BIT(ret))));
//     if(kernMemCurr >= KERNELMEM_END)
//     {
//         kernMemCurr = FREEMEM_KERNEL;
//         if(mem_full())
//         {
//             printk("Memory is full\n");
//             assert(0);
//         }
//     }
//     return ret;
// }

static inline bool if_page_used(uint64_t page_free) {
    uint64_t word = page_free >> 6;         /* /64 */
    uint64_t bit = page_free & 63;         /* %64 */
    return (page_mem_bitmap[word] >> bit) & 1ULL;
}
static inline void which_page_used(uint64_t first_page, uint64_t number) {
    uint64_t page = first_page;
    for (uint64_t i = 0; i < number; ++i, ++page) {
        uint64_t word = page >> 6;
        uint64_t bit = page & 63;
        page_mem_bitmap[word] |= (1ULL << bit);
    }
}
ptr_t allocPage(int numPage)
{
    if (numPage <= 0) 
        return (ptr_t)0;

    // align PAGE_SIZE
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    uintptr_t addr_begin = (uintptr_t)ret;
    uintptr_t addr_end = addr_begin + (uintptr_t)numPage * PAGE_SIZE;

    if (addr_begin < (uintptr_t)KERNELMEM_START || addr_end > (uintptr_t)KERNELMEM_END) {
        return (ptr_t)0; 
    }
    uint64_t first_page = ((uintptr_t)addr_begin - (uintptr_t)KERNELMEM_START) / PAGE_SIZE;
    for (uint64_t i = 0; i < (uint64_t)numPage; ++i) {
        if (if_page_used(first_page + i)) {
            return (ptr_t)0;
        }
    }
    which_page_used(first_page, (uint64_t)numPage);
    kernMemCurr = (ptr_t)addr_end;
    return ret;
}

// NOTE: Only need for S-core to alloc 2MB large page
#ifdef S_CORE
static ptr_t largePageMemCurr = LARGE_PAGE_FREEMEM;
ptr_t allocLargePage(int numPage)
{
    // align LARGE_PAGE_SIZE
    ptr_t ret = ROUND(largePageMemCurr, LARGE_PAGE_SIZE);
    largePageMemCurr = ret + numPage * LARGE_PAGE_SIZE;
    return ret;    
}
#endif

void freePage(ptr_t baseAddr)
{
    // TODO [P4-task1] (design you 'freePage' here if you need):
    // [p4-task1]
    if (baseAddr == (ptr_t)NULL) 
        return;

    uintptr_t addr = (uintptr_t)baseAddr;
    if (baseAddr < KERNELMEM_START || baseAddr >= KERNELMEM_END)
        return;
    
    uint64_t page_free = (uint64_t)((addr - (uintptr_t)KERNELMEM_START) / PAGE_SIZE);
    if (page_free >= 65536) return;
    /* calculate index and offset */
    uint64_t word = page_free >> 6;       /* page_free / 64 */
    uint64_t bit  = page_free & 63;        /* page_free % 64 */
    uint64_t mask = 1ULL << bit;
    if ((page_mem_bitmap[word] & mask) == 0) {
        return;
    }

    page_mem_bitmap[word] &= ~mask;
}
size_t sys_get_free_memory(void){
    size_t free_pages = 0;
    for(size_t i=0;i<TOTAL_PAGES;i++){
        if(!bitmap_get(i)){
            free_pages++;

        }
    }
    return free_pages * PAGE_SIZE;
}

void free_all_pages(pcb_t* pcb)
{
    PTE *pgd = (PTE*)pcb->pgdir;

    for(int i=0;i<256;i++)
    {
        if((pgd[i] & _PAGE_PRESENT)==0 )
        {
            continue;
        }
        PTE *pmd = (uintptr_t *)pa2kva((get_pa(pgd[i])));
        for(int j=0;j<512;j++)
        {
            if((pmd[j] & _PAGE_PRESENT)==0)
            {
                continue;
            }
            PTE *pte = (uintptr_t *)pa2kva((get_pa(pmd[j])));
            for(int k=0;k<512;k++)
            {
                if((pte[k] & _PAGE_PRESENT)==0)
                {
                    continue;
                }
                
                freePage(pa2kva(get_pa(pte[k])));
                pte[k] =0;
                //pte[k] &= ~1UL;

            }
            freePage(pa2kva(get_pa(pmd[j])));
            pmd[j] = 0;
        }
        freePage(pa2kva(get_pa(pgd[i])));
        pgd[i] = 0;
    }
    freePage(pcb->pgdir);
    freePage((pcb->kernel_sp - 8) & ~(PAGE_SIZE - 1));
    
    for(int i=0; i<USER_PAGE_MAX_NUM; i++){
        if(get_pgdir_id(pcb->pgdir) == alloc_info[i].pgdir_id){
            alloc_info[i].uva = 0;
            alloc_info[i].pa = 0;
            free_swap_sector(alloc_info[i].on_disk_sec);
            alloc_info[i].on_disk_sec = 0; 
            if(alloc_info[i].status == MEM){
            page_count--;
        }
            alloc_info[i].pgdir_id = 0;
            alloc_info[i].status = FREE;
        }
    }
    for(int i = 0;i<KERN_PAGE_MAX_NUM;i++){
        if(get_pgdir_id(pcb->pgdir) == alloc_mem[i].pgdir_id){
             alloc_mem[i].count = 0;
        alloc_mem[i].mem_number = -1;
        alloc_mem[i].pgdir_id = 0;
        }
    }


}


void *kmalloc(size_t size)
{
    // TODO [P4-task1] (design you 'kmalloc' here if you need):
}


/* this is used for mapping kernel virtual address into user page table */
void share_pgtable(uintptr_t dest_pgdir, uintptr_t src_pgdir)
{
    // TODO [P4-task1] share_pgtable:
    memcpy((void *)dest_pgdir, (void *)src_pgdir, PAGE_SIZE);

}

PTE* get_pte(uintptr_t va, uintptr_t pgdir)
{
    uint64_t vpn2 = va >> (NORMAL_PAGE_SHIFT + PPN_BITS + PPN_BITS);
    uint64_t vpn1 = (vpn2 << PPN_BITS) ^ (va >> (NORMAL_PAGE_SHIFT + PPN_BITS));
    uint64_t vpn0 = (vpn2 << (PPN_BITS + PPN_BITS)) 
                    ^ (vpn1 << PPN_BITS) 
                    ^ (va >> NORMAL_PAGE_SHIFT);

    PTE *pgd = (PTE*)pgdir;

    // 一级页表
    if (pgd[vpn2] == 0) {
        set_pfn(&pgd[vpn2], kva2pa(allocPage(1)) >> NORMAL_PAGE_SHIFT);
        set_attribute(&pgd[vpn2], _PAGE_PRESENT);
        clear_pgdir(pa2kva(get_pa(pgd[vpn2])));
    }

    // 二级页表
    PTE *pmd = (PTE *)pa2kva(get_pa(pgd[vpn2]));
    if (pmd[vpn1] == 0) {
        set_pfn(&pmd[vpn1], kva2pa(allocPage(1)) >> NORMAL_PAGE_SHIFT);
        set_attribute(&pmd[vpn1], _PAGE_PRESENT);
        clear_pgdir(pa2kva(get_pa(pmd[vpn1])));
    }

    // 三级页表
    PTE *pte = (PTE *)pa2kva(get_pa(pmd[vpn1]));
    return &pte[vpn0];
}

void add_to_alloc_mem(int info_idx)
{
    for(int i = 0; i < KERN_PAGE_MAX_NUM; i++){
        if(alloc_mem[i].mem_number == -1){    // 找到空位
            alloc_mem[i].mem_number = info_idx;
            alloc_mem[i].pgdir_id   = alloc_info[info_idx].pgdir_id;
            alloc_mem[i].count      = mem_swap_count;      // CLOCK 算法的访问位
            return;
        }
    }
}
void remove_from_alloc_mem(int info_idx)
{
    for(int i = 0; i < KERN_PAGE_MAX_NUM; i++){
        if(alloc_mem[i].mem_number == info_idx){
            alloc_mem[i].mem_number = -1;
            alloc_mem[i].pgdir_id = 0;
            alloc_mem[i].count = 0;
            return;
        }
    }
}

int get_lfu_page()
{
    int victim = -1;
    int min_count = 0x7fffffff;   // 足够大

    for (int i = 0; i < KERN_PAGE_MAX_NUM; i++) {

        if (alloc_mem[i].mem_number != -1) { // 有效项

            if (alloc_mem[i].count < min_count) {
                min_count = alloc_mem[i].count;
                victim = alloc_mem[i].mem_number; 
            }
        }
    }

    return victim;   // victim 是 alloc_info[] 的下标
}

// 设置 alloc_info 为 MEM 状态
void alloc_info_set_mem(uintptr_t va, uintptr_t pa, uintptr_t pgdir)
{
    for(int i = 0; i < USER_PAGE_MAX_NUM; i++){
        if(alloc_info[i].status == FREE){
            alloc_info[i].uva = (va >> NORMAL_PAGE_SHIFT) << NORMAL_PAGE_SHIFT; // 页对齐
            alloc_info[i].pa = pa;
            alloc_info[i].pgdir_id = get_pgdir_id(pgdir);
            alloc_info[i].on_disk_sec = 0;   // -1 表示未换出
            alloc_info[i].status = MEM;
            page_count++;
            
            break;
        }
    }
}

/* allocate physical page for `va`, mapping it into `pgdir`,
   return the kernel virtual address for the page
   */
uintptr_t alloc_page_helper(uintptr_t va, uintptr_t pgdir)
{
    va &= VA_MASK;
    PTE* pte = get_pte(va, pgdir);
    if(*pte == 0){
        // 该虚地址从未被分配，分配一个新的页
        ptr_t pa = kva2pa(allocPage(1));
        set_pfn(pte, pa >> NORMAL_PAGE_SHIFT);
    }
    set_attribute(
        pte, _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                        _PAGE_EXEC | _PAGE_ACCESSED | _PAGE_DIRTY | _PAGE_USER | _PAGE_GLOBAL);
    return pa2kva(get_pa(*pte));

}

int mapping_swap(uintptr_t va, uintptr_t pa, uintptr_t pgdir){
    va &= VA_MASK;
    PTE* pte = get_pte(va, pgdir);
    if(*pte==0){
        set_pfn(pte, pa >> NORMAL_PAGE_SHIFT);
        alloc_info_set_mem(va, pa, pgdir);
        set_attribute(
            pte, _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                            _PAGE_EXEC | _PAGE_ACCESSED | _PAGE_DIRTY | _PAGE_USER);
        return 1;
    }
    return 0;
}


void init_uva_alloc(){
    // 计数器复位
    page_count = 0;
    for(int i=0; i<USER_PAGE_MAX_NUM; i++){
        alloc_info[i].uva = 0;
        alloc_info[i].pa = 0;
        alloc_info[i].on_disk_sec = 0;
        alloc_info[i].pgdir_id = 0;
        alloc_info[i].status = FREE;
    }
    for(int i=0;i<KERN_PAGE_MAX_NUM;i++){
        alloc_mem[i].count = 0;
        alloc_mem[i].mem_number = -1;
        alloc_mem[i].pgdir_id = 0;
    }
}

// 换出页面并返回info结点
alloc_info_t* swap_page(uintptr_t avoid_uva){
    int  i= get_lfu_page();
    alloc_info_t* info = &alloc_info[i];
    int sec = alloc_swap_sector_circular();
    bios_sd_write(info->pa, PAGE_SIZE/SECTOR_SIZE, sec);
    info->on_disk_sec = sec;
    PTE* pte = get_pte(info->uva, pcb[info->pgdir_id].pgdir);
    *pte &= ~(_PAGE_PRESENT);
    page_count--;
    
    clear_pgdir(pa2kva(info->pa));
    local_flush_tlb_all();
    info->status = SWAPED;
    printk("[OUT idx=%d vpn=%lx] ", 
                i, info->uva >> NORMAL_PAGE_SHIFT);
    remove_from_alloc_mem(i);
    mem_swap_count++;
    return info;
}



/*alloc_info_t* swap_page(uintptr_t avoid_uva)
{
    int start = swap_clock;

    while (1) {
        alloc_info_t* info = &alloc_info[swap_clock];
        if (info->status == MEM && info->uva != avoid_uva) {
            // --- 换出 ---
            int sec = alloc_swap_sector_circular();
            bios_sd_write(info->pa, PAGE_SIZE/SECTOR_SIZE, sec);
            info->on_disk_sec = sec;

            // 清页表
            PTE* pte = get_pte(info->uva, pcb[info->pgdir_id].pgdir);
            *pte &= ~(_PAGE_PRESENT);
            page_count--;
            
            //PTE *pte = get_pte(info->uva, pcb[info->pgdir_id].pgdir);
            clear_pgdir(pa2kva(info->pa));
            local_flush_tlb_all();

            info->status = SWAPED;
            // FIFO 指针后移
            printk("[OUT idx=%d vpn=%lx] ", 
                swap_clock, info->uva >> NORMAL_PAGE_SHIFT);
            swap_clock = (swap_clock + 1) % USER_PAGE_MAX_NUM;
            return info;
        }

        // FIFO 指针后移
        swap_clock = (swap_clock + 1) % USER_PAGE_MAX_NUM;

        // 一圈找完了也没有（正常不会发生）
        if (swap_clock == start)
            return NULL;
    }
}*/


ptr_t check_if_swaped(int numPage, uintptr_t uva)
{
    // step1：检查是否是被换出的页面
    //printk("page ");
    for(int i=0; i<USER_PAGE_MAX_NUM; i++){
        if(alloc_info[i].status == SWAPED){
            alloc_info_t* in_info = &alloc_info[i];
            if(in_info->uva == uva && in_info->pgdir_id == pgdir_id){
                // 换出一页腾出空间
                alloc_info_t* out_info = swap_page(uva);
                in_info->pa = out_info->pa;
                page_count++;
                // 建立新映射
                mapping_swap(in_info->uva, in_info->pa, current_running->pgdir);
                local_flush_tlb_all();
                // 重新读入内存
                bios_sd_read(in_info->pa, PAGE_SIZE/SECTOR_SIZE, in_info->on_disk_sec);
                in_info->on_disk_sec = 0;
                in_info->status = MEM;
                add_to_alloc_mem(i);
                printk("[IN  idx=%d vpn=%lx] ",
                    i, in_info->uva >> NORMAL_PAGE_SHIFT);
                return pa2kva(in_info->pa);
            }
        }
    }
    
    for(int i=0; i<USER_PAGE_MAX_NUM; i++){
        alloc_info_t* in_info = &alloc_info[i];
        if(in_info->status == FREE){
            in_info->uva = uva;
            in_info->pgdir_id = pgdir_id;
            // step3: 检查是否需要换出页
            if(page_count >= KERN_PAGE_MAX_NUM){
                alloc_info_t* out_info = swap_page(uva);
                
                in_info->pa = out_info->pa;
            } else {
                in_info->pa = kva2pa(allocPage(1));
                
            }
            page_count++;
            
            in_info->status = MEM;
            add_to_alloc_mem(i);
            return pa2kva(in_info->pa);
        }
    }
    return 0;
}


uintptr_t page_fault(uintptr_t va, uintptr_t pgdir)
{
    va &= VA_MASK;
    pgdir_id = get_pgdir_id(pgdir);
    PTE* pte = get_pte(va, pgdir);
    
    if(*pte == 0 || !(*pte & _PAGE_PRESENT)){

        // 该虚地址从未被分配，分配一个新的页或该虚地址对应的物理页被换出
        ptr_t pa = kva2pa(check_if_swaped(1, (va>>NORMAL_PAGE_SHIFT)<<NORMAL_PAGE_SHIFT));
        set_pfn(pte, pa >> NORMAL_PAGE_SHIFT);
    }
    set_attribute(
            pte, _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                            _PAGE_EXEC | _PAGE_ACCESSED | _PAGE_DIRTY | _PAGE_USER);
    return pa2kva(get_pa(*pte));
}




uintptr_t shm_page_get(int key)
{
    // TODO [P4-task4] shm_page_get:
}

void shm_page_dt(uintptr_t addr)
{
    // TODO [P4-task4] shm_page_dt:
}


