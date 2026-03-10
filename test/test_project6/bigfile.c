#include <stdio.h>
#include <unistd.h>
#include <string.h>


#define BIGSZ   (128u * 1024u * 1024u)

int main(void)
{
    const char *fn = "big";
    char buf[16];

    int fd = sys_open(fn, O_RDWR);
    if (fd < 0) {
        printf("open %s failed\n", fn);
        return -1;
    }

    const char *head = "BEGIN";
    if (sys_write(fd, (char *)head, 5) != 5) {
        printf("write head failed\n");
        sys_close(fd);
        return -1;
    }

    int pos = sys_lseek(fd, (int)(BIGSZ - 5), SEEK_SET);
    if (pos < 0) {
        printf("lseek to end failed\n");
        sys_close(fd);
        return -1;
    }

    const char *tail = "END!!";
    if (sys_write(fd, (char *)tail, 5) != 5) {
        printf("write tail failed\n");
        sys_close(fd);
        return -1;
    }

    sys_close(fd);
    fd = sys_open(fn, O_RDONLY);
    if (fd < 0) {
        printf("reopen %s failed\n", fn);
        return -1;
    }

    memset(buf, 0, sizeof(buf));
    sys_lseek(fd, 0, SEEK_SET);
    sys_read(fd, buf, 5);
    printf("head: %s\n", buf);   // 期望 BEGIN

    memset(buf, 0, sizeof(buf));
    sys_lseek(fd, (int)(BIGSZ - 5), SEEK_SET);
    sys_read(fd, buf, 5);
    printf("tail: %s\n", buf);   // 期望 END!!

    // 读一个空洞位置：理论上应读到 0
    unsigned char z = 0xAA;
    sys_lseek(fd, (int)(64u * 1024u * 1024u), SEEK_SET); // 64MB
    sys_read(fd, (char *)&z, 1);
    printf("hole byte @64MB = 0x%02x (expect 0x00)\n", z);

    sys_close(fd);
    printf("bigfile test done (file size should be >= 128MB)\n");
    return 0;
}
