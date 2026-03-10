#ifndef __INCLUDE_OS_FS_H__
#define __INCLUDE_OS_FS_H__

#include <type.h>

/* macros of file system */
#define SUPERBLOCK_MAGIC 0xDF4C4459
#define NUM_FDESCS 16

#define FS_SECTOR_SIZE 512
#define FS_BLOCK_SIZE  4096
#define FS_SECTORS_PER_BLOCK (FS_BLOCK_SIZE / FS_SECTOR_SIZE)
#define FS_INODE_COUNT    4096
/* ===== FS constants ===== */
#define FS_NAME_LEN 28

/* inode types */
#define INODE_TYPE_FREE 0
#define INODE_TYPE_FILE 1
#define INODE_TYPE_DIR  2

/* inode direct blocks */
#define NDIRECT 12


/* data structures of file system */
typedef struct superblock {
    // TODO [P6-task1]: Implement the data structure of superblock
    uint32_t magic;              // SUPERBLOCK_MAGIC

    /* basic geometry */
    uint32_t fs_start_sector;    // FS 起始绝对扇区号（你从 64MB 开始就填 131072）
    uint32_t fs_total_sectors;   // FS 总扇区数（512MB -> 1048576）

    /* layout: offsets in sectors, relative to fs_start_sector */
    uint32_t inode_map_offset;   // inode bitmap 起始偏移（扇区）
    uint32_t inode_map_sectors;  // inode bitmap 占用扇区数

    uint32_t block_map_offset;   // block bitmap 起始偏移（扇区）
    uint32_t block_map_sectors;  // block bitmap 占用扇区数

    uint32_t inode_table_offset; // inode table 起始偏移（扇区）
    uint32_t inode_table_sectors;// inode table 占用扇区数
    uint32_t inode_count;        // inode 总数

    uint32_t data_offset;        // 数据区起始偏移（扇区）
    uint32_t data_sectors;       // 数据区总扇区数

    /* entry sizes */
    uint32_t inode_entry_size;   // sizeof(inode_t) = 128
    uint32_t dentry_entry_size;  // sizeof(dentry_t) = 32

    /* block geometry */
    uint32_t block_size;         // e.g., 4096
    uint32_t sectors_per_block;  // block_size / 512
    uint8_t reserved[512 - 16 * 4];
} superblock_t;

typedef struct dentry {
    // TODO [P6-task1]: Implement the data structure of directory entry
    char     name[FS_NAME_LEN];  // 文件/目录名（建议写入前先清零，保证末尾 '\0'）
    uint32_t inode_no;           // inode 编号（inode table 下标）
} dentry_t;

typedef struct inode { 
    // TODO [P6-task1]: Implement the data structure of inode
    uint8_t  type;               // INODE_TYPE_*
    uint8_t  mode;               // 权限/属性（可选，不用也行）
    uint16_t nlink;              // 硬链接数

    uint32_t size;               // 文件大小(字节) / 目录大小(字节)


    /* block indices (store block-id, not sector) */
    uint32_t direct_addrs[NDIRECT]; // 12 direct blocks

    /* multi-level indirect (reserved for larger files) */
    uint32_t indirect1;          // 1st level indirect block id
    uint32_t indirect2;          // 2nd level indirect block id
    uint32_t indirect3;          // 3rd level indirect block id
    uint8_t  pad[128 - 68];
} inode_t;

typedef struct fdesc {
    // TODO [P6-task2]: Implement the data structure of file descriptor
    uint8_t  used;       // 0 free, 1 used
    uint8_t  mode;       // O_RDONLY/O_WRONLY/O_RDWR
    uint16_t _pad;
    uint32_t inode_no;   // 打开的文件 inode 号
    uint32_t rpos;       // 读指针
    uint32_t wpos;       // 写指针
} fdesc_t;

/* compile-time size checks */
_Static_assert(sizeof(superblock_t) == 512, "superblock_t must be 512B");
_Static_assert(sizeof(dentry_t) == 32, "dentry_t must be 32B");
_Static_assert(sizeof(inode_t) == 128, "inode_t must be 128B");


/* modes of do_open */
#define O_RDONLY 1  /* read only open */
#define O_WRONLY 2  /* write only open */
#define O_RDWR   3  /* read/write open */

/* whence of do_lseek */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* fs function declarations */
extern int do_mkfs(int force);
extern int do_statfs(void);
extern int do_cd(char *path);
extern int do_mkdir(char *path);
extern int do_rmdir(char *path);
extern int do_ls(char *path, int option);
extern int do_open(char *path, int mode);
extern int do_read(int fd, char *buff, int length);
extern int do_write(int fd, char *buff, int length);
extern int do_close(int fd);
extern int do_ln(char *src_path, char *dst_path);
extern int do_rm(char *path);
extern int do_lseek(int fd, int offset, int whence);
extern void fs_init(void);



#endif