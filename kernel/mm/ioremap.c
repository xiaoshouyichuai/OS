#include <os/ioremap.h>
#include <os/mm.h>
#include <pgtable.h>
#include <type.h>

// maybe you can map it to IO_ADDR_START ?
static uintptr_t io_base = IO_ADDR_START;




int ioremap_page(uintptr_t va, uintptr_t pa, uintptr_t pgdir){
    va &= VA_MASK;
    PTE* pte = get_pte(va, pgdir);
    if(*pte==0){
        set_pfn(pte, pa >> NORMAL_PAGE_SHIFT);
        set_attribute(
            pte, _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                            _PAGE_EXEC | _PAGE_ACCESSED | _PAGE_DIRTY );
        return 1;
    }
    return 0;
}

static inline unsigned long roundup_page(unsigned long x)
{
    return (x + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
}


void *ioremap(unsigned long phys_addr, unsigned long size)
{
    // TODO: [p5-task1] map one specific physical region to virtual address
    if (size == 0)
        return NULL;
    unsigned long off     = phys_addr & (PAGE_SIZE - 1);
    unsigned long pa_base = phys_addr & ~(PAGE_SIZE - 1);
    unsigned long map_sz  = roundup_page(size + off);

    uintptr_t va_base = io_base;

    for (unsigned long i = 0; i < map_sz; i += PAGE_SIZE) {
        ioremap_page(va_base + i, pa_base + i, pa2kva(PGDIR_PA));
    }

    io_base += map_sz;

    local_flush_tlb_all();
    local_flush_icache_all();

    return (void *)(va_base + off);
}

void iounmap(void *io_addr)
{
    // TODO: [p5-task1] a very naive iounmap() is OK
    // maybe no one would call this function?
}
