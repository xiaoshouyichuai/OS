#include <kernel.h>
#define STR      0x54000000    /* address of pipe      */

char out[10];
int main()
{   
    int number;
    int *str = (int *)STR;
    number = *str;
    number += 10;
    *str = number;
    my_itoa(number, out);
    bios_putstr("add10=");
    bios_putstr(out);
    bios_putchar('\n');
    return 0;
}