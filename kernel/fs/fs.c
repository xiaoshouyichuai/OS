#include <os/string.h>
#include <os/fs.h>
#include <os/kernel.h>
#include <printk.h>
#include <pgtable.h>

static fdesc_t fdesc_array[NUM_FDESCS];

#define FS_START_SECTOR   (64 * 1024 * 1024 / FS_SECTOR_SIZE)
#define FS_TOTAL_SECTORS  (512 * 1024 * 1024 / FS_SECTOR_SIZE)
#define NINDIR (FS_BLOCK_SIZE / sizeof(uint32_t))  // 4096/4=1024
static uint8_t sec_buf[FS_SECTOR_SIZE] __attribute__((aligned(64)));//512B 扇区级 I/O 临时区
static uint8_t blk_buf[FS_BLOCK_SIZE]  __attribute__((aligned(4096)));//4KB 块级 I/O 临时区
static uint8_t inode_buf[2 * FS_SECTOR_SIZE] __attribute__((aligned(64)));//读 inode 防跨扇区的临时区
static uint8_t blk_buf2[FS_BLOCK_SIZE] __attribute__((aligned(4096)));//多级间接需要的额外块缓冲
static uint8_t blk_buf3[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t zero_blk[FS_BLOCK_SIZE] __attribute__((aligned(4096)));//写全零块用的模板缓冲区

static uint32_t fs_cwd_ino = 0;   // 当前目录 inode，mkfs 后默认就是 root=0
//向上取整的除法
static inline uint32_t ceil_div_u32(uint32_t a, uint32_t b)
{
    return (a + b - 1) / b;
}
//把 x 向上对齐到 a 的整数倍
static inline uint32_t align_up_u32(uint32_t x, uint32_t a)
{
    return (x + a - 1) / a * a;
}

static inline void fs_read(void *buf, uint32_t nsec, uint32_t sec)
{
    bios_sd_read((unsigned)kva2pa((uintptr_t)buf), nsec, sec);
}

static inline void fs_write(void *buf, uint32_t nsec, uint32_t sec)
{
    bios_sd_write((unsigned)kva2pa((uintptr_t)buf), nsec, sec);
}
//把位图 bitmap 里的某一位清 0
static inline void bit_clear_u8(uint8_t *bm, uint32_t bit)
{
    bm[bit >> 3] &= ~(1u << (bit & 7));
}
//把数据块号block_id换算成“磁盘绝对扇区号
static inline uint32_t data_block_to_abs_sector(const superblock_t *sb, uint32_t block_id)
{
    return sb->fs_start_sector + sb->data_offset + block_id * sb->sectors_per_block;
}
//找空闲位
static inline int bit_test_u8(const uint8_t *bm, uint32_t bit)
{
    return (bm[bit >> 3] >> (bit & 7)) & 1;
}
//在数据块位图block_map里把某个 block_id 标记为空闲
static int free_block_bit(const superblock_t *sb, uint32_t block_id)
{
    uint32_t total_blocks = sb->data_sectors / sb->sectors_per_block;
    if (block_id >= total_blocks) return -1;

    uint32_t bit = block_id;
    uint32_t sec_idx = bit / (FS_SECTOR_SIZE * 8);
    uint32_t bit_in_sec = bit % (FS_SECTOR_SIZE * 8);

    uint32_t abs = sb->fs_start_sector + sb->block_map_offset + sec_idx;
    fs_read(sec_buf, 1, abs);
    bit_clear_u8(sec_buf, bit_in_sec);
    fs_write(sec_buf, 1, abs);
    return 0;
}

//释放一级间接块指向的所有数据块，并释放这张一级间接表块本身
static void free_indir1(const superblock_t *sb, uint32_t bid)
{
    if (!bid) return;
    fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, bid));
    uint32_t *a = (uint32_t *)blk_buf;
    for (uint32_t i = 0; i < NINDIR; i++) {
        if (a[i]) free_block_bit(sb, a[i]);
    }
    free_block_bit(sb, bid); // 释放这张表本身
}

static void free_indir2(const superblock_t *sb, uint32_t bid)
{
    if (!bid) return;
    fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, bid));
    uint32_t *lv2 = (uint32_t *)blk_buf;
    for (uint32_t i = 0; i < NINDIR; i++) {
        if (!lv2[i]) continue;
        // lv2[i] 是一级表块
        fs_read(blk_buf2, sb->sectors_per_block, data_block_to_abs_sector(sb, lv2[i]));
        uint32_t *lv1 = (uint32_t *)blk_buf2;
        for (uint32_t j = 0; j < NINDIR; j++) {
            if (lv1[j]) free_block_bit(sb, lv1[j]);
        }
        free_block_bit(sb, lv2[i]); // 释放一级表块
    }
    free_block_bit(sb, bid); // 释放二级表块
}

static void free_indir3(const superblock_t *sb, uint32_t bid)
{
    if (!bid) return;
    fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, bid));
    uint32_t *lv3 = (uint32_t *)blk_buf;

    for (uint32_t i = 0; i < NINDIR; i++) {
        uint32_t bid2 = lv3[i];
        if (!bid2) continue;

        fs_read(blk_buf2, sb->sectors_per_block, data_block_to_abs_sector(sb, bid2));
        uint32_t *lv2 = (uint32_t *)blk_buf2;

        for (uint32_t j = 0; j < NINDIR; j++) {
            uint32_t bid1 = lv2[j];
            if (!bid1) continue;

            fs_read(blk_buf3, sb->sectors_per_block, data_block_to_abs_sector(sb, bid1));
            uint32_t *lv1 = (uint32_t *)blk_buf3;

            for (uint32_t k = 0; k < NINDIR; k++) {
                if (lv1[k]) free_block_bit(sb, lv1[k]);
            }
            free_block_bit(sb, bid1);
        }
        free_block_bit(sb, bid2);
    }
    free_block_bit(sb, bid);
}
//释放一个inode所占用的所有数据块（直接块 + 1/2/3 级间接块），并把inode的指针字段清零
static void free_inode_data_blocks_all(const superblock_t *sb, inode_t *ino)
{
    for (uint32_t i = 0; i < NDIRECT; i++) {
        if (ino->direct_addrs[i]) {
            free_block_bit(sb, ino->direct_addrs[i]);
            ino->direct_addrs[i] = 0;
        }
    }
    free_indir1(sb, ino->indirect1); ino->indirect1 = 0;
    free_indir2(sb, ino->indirect2); ino->indirect2 = 0;
    free_indir3(sb, ino->indirect3); ino->indirect3 = 0;
    ino->size = 0;
}

//格式化（创建一个全新的文件系统）
int do_mkfs(int force)
{
    // TODO [P6-task1]: Implement do_mkfs
    memset(sec_buf, 0, sizeof(sec_buf));
    fs_read(sec_buf, 1, FS_START_SECTOR);

    superblock_t oldsb;
    memcpy((void *)&oldsb, sec_buf, sizeof(oldsb));

    int looks_like_fs = (oldsb.magic == SUPERBLOCK_MAGIC) &&
                        (oldsb.fs_start_sector == FS_START_SECTOR) &&
                        (oldsb.block_size == FS_BLOCK_SIZE) &&
                        (oldsb.sectors_per_block == FS_SECTORS_PER_BLOCK) &&
                        (oldsb.fs_total_sectors == FS_TOTAL_SECTORS);

    if (looks_like_fs && !force) {
        printk("[FS] already formatted. use mkfs -f to force.\n");
        return -1;
    }

    superblock_t sb;
    memset(&sb, 0, sizeof(sb));
    sb.magic = SUPERBLOCK_MAGIC;
    sb.fs_start_sector  = FS_START_SECTOR;
    sb.fs_total_sectors = FS_TOTAL_SECTORS;
    sb.block_size        = FS_BLOCK_SIZE;         // 4096
    sb.sectors_per_block = FS_SECTORS_PER_BLOCK;  // 8
    sb.inode_count       = FS_INODE_COUNT;
    sb.inode_entry_size  = sizeof(inode_t);   // 128
    sb.dentry_entry_size = sizeof(dentry_t);  // 32

    const uint32_t sb_sectors = 1;
    uint32_t inode_map_bytes   = ceil_div_u32(sb.inode_count, 8);
    uint32_t inode_map_sectors = ceil_div_u32(inode_map_bytes, FS_SECTOR_SIZE);

    uint32_t inode_table_bytes   = sb.inode_count * sb.inode_entry_size;
    uint32_t inode_table_sectors = ceil_div_u32(inode_table_bytes, FS_SECTOR_SIZE);

    sb.inode_map_offset  = sb_sectors;
    sb.inode_map_sectors = inode_map_sectors;

    //block bitmap depends on data blocks => iterate to stabilize 
    uint32_t block_map_sectors = 1;
    for (int it = 0; it < 8; it++) {
        sb.block_map_offset  = sb.inode_map_offset + sb.inode_map_sectors;
        sb.block_map_sectors = block_map_sectors;

        sb.inode_table_offset  = sb.block_map_offset + sb.block_map_sectors;
        sb.inode_table_sectors = inode_table_sectors;

        uint32_t data_off_unaligned = sb.inode_table_offset + sb.inode_table_sectors;
        sb.data_offset = align_up_u32(data_off_unaligned, sb.sectors_per_block);

        sb.data_sectors = sb.fs_total_sectors - sb.data_offset;

        uint32_t data_blocks = sb.data_sectors / sb.sectors_per_block; // 4KB blocks
        uint32_t block_map_bytes = ceil_div_u32(data_blocks, 8);
        uint32_t new_block_map_sectors = ceil_div_u32(block_map_bytes, FS_SECTOR_SIZE);

        if (new_block_map_sectors == block_map_sectors)
            break;
        block_map_sectors = new_block_map_sectors;
    }

    memset(sec_buf, 0, sizeof(sec_buf));
    memcpy(sec_buf, (uint8_t *)&sb, sizeof(sb));
    fs_write(sec_buf, 1, sb.fs_start_sector + 0);

    for (uint32_t i = 0; i < sb.inode_map_sectors; i++) {
        memset(sec_buf, 0, sizeof(sec_buf));
        fs_write(sec_buf, 1, sb.fs_start_sector + sb.inode_map_offset + i);
    }
    //set bit 0
    memset(sec_buf, 0, sizeof(sec_buf));
    sec_buf[0] |= 1u << 0;
    fs_write(sec_buf, 1, sb.fs_start_sector + sb.inode_map_offset);

    for (uint32_t i = 0; i < sb.block_map_sectors; i++) {
        memset(sec_buf, 0, sizeof(sec_buf));
        fs_write(sec_buf, 1, sb.fs_start_sector + sb.block_map_offset + i);
    }
    //allocate data block 0 
    memset(sec_buf, 0, sizeof(sec_buf));
    sec_buf[0] |= 1u << 0;
    fs_write(sec_buf, 1, sb.fs_start_sector + sb.block_map_offset);

    memset(blk_buf, 0, sizeof(blk_buf));
    uint32_t inode_tbl_abs = sb.fs_start_sector + sb.inode_table_offset;
    uint32_t left = sb.inode_table_sectors;
    uint32_t cur  = inode_tbl_abs;
    while (left > 0) {
        uint32_t n = (left > sb.sectors_per_block) ? sb.sectors_per_block : left;
        fs_write(blk_buf, n, cur);
        cur  += n;
        left -= n;
    }

    inode_t root;
    memset(&root, 0, sizeof(root));
    root.type  = INODE_TYPE_DIR;
    root.mode  = 0;
    root.nlink = 2;  // "." and ".."
    root.size  = 2 * sizeof(dentry_t);
    root.direct_addrs[0] = 0; 

    memset(sec_buf, 0, sizeof(sec_buf));
    memcpy(sec_buf, (uint8_t *)&root, sizeof(root));
    fs_write(sec_buf, 1, inode_tbl_abs);

    memset(blk_buf, 0, sizeof(blk_buf));
    dentry_t *de = (dentry_t *)blk_buf;

    memset(&de[0], 0, sizeof(dentry_t));
    strncpy(de[0].name, ".", FS_NAME_LEN);
    de[0].inode_no = 0;

    memset(&de[1], 0, sizeof(dentry_t));
    strncpy(de[1].name, "..", FS_NAME_LEN);
    de[1].inode_no = 0;

    uint32_t data_abs = sb.fs_start_sector + sb.data_offset; // data block 0 start sector
    fs_write(blk_buf, sb.sectors_per_block, data_abs);
    fs_cwd_ino = 0;
    memset(fdesc_array, 0, sizeof(fdesc_array));
    printk("[FS] mkfs done\n");
    printk("[FS] start=%u total=%u\n", sb.fs_start_sector, sb.fs_total_sectors);
    printk("[FS] inode_map off=%u sec=%u\n", sb.inode_map_offset, sb.inode_map_sectors);
    printk("[FS] block_map off=%u sec=%u\n", sb.block_map_offset, sb.block_map_sectors);
    printk("[FS] inode_tbl off=%u sec=%u (inode_size=%u cnt=%u)\n",
           sb.inode_table_offset, sb.inode_table_sectors, sb.inode_entry_size, sb.inode_count);
    printk("[FS] data off=%u sec=%u (blk=%uB spb=%u)\n",
           sb.data_offset, sb.data_sectors, sb.block_size, sb.sectors_per_block);

    return 0;
}

//统计文件系统使用情况
int do_statfs(void)
{
    superblock_t sb;
    memset(sec_buf, 0, sizeof(sec_buf));
    fs_read(sec_buf, 1, FS_START_SECTOR);
    memcpy((void *)&sb, sec_buf, sizeof(sb));

    if (sb.magic != SUPERBLOCK_MAGIC) {
        printk("[FS] statfs: no filesystem (bad magic)\n");
        return -1;
    }

    uint32_t used_inodes = 0;
    uint32_t total_inodes = sb.inode_count;

    uint32_t inode_map_abs = sb.fs_start_sector + sb.inode_map_offset;
    for (uint32_t s = 0; s < sb.inode_map_sectors; s++) {
        fs_read(sec_buf, 1, inode_map_abs + s);

        uint32_t base_bit = s * FS_SECTOR_SIZE * 8;
        uint32_t end_bit  = base_bit + FS_SECTOR_SIZE * 8;
        if (end_bit > total_inodes) end_bit = total_inodes;

        for (uint32_t b = base_bit; b < end_bit; b++) {
            if (bit_test_u8(sec_buf, b - base_bit))
                used_inodes++;
        }
    }
    uint32_t free_inodes = total_inodes - used_inodes;
    uint32_t total_blocks = sb.data_sectors / sb.sectors_per_block;
    uint32_t used_blocks = 0;

    uint32_t block_map_abs = sb.fs_start_sector + sb.block_map_offset;
    for (uint32_t s = 0; s < sb.block_map_sectors; s++) {
        fs_read(sec_buf, 1, block_map_abs + s);

        uint32_t base_bit = s * FS_SECTOR_SIZE * 8;
        uint32_t end_bit  = base_bit + FS_SECTOR_SIZE * 8;
        if (end_bit > total_blocks) end_bit = total_blocks;

        for (uint32_t b = base_bit; b < end_bit; b++) {
            if (bit_test_u8(sec_buf, b - base_bit))
                used_blocks++;
        }
    }
    uint32_t free_blocks = total_blocks - used_blocks;

    printk("[FS] statfs\n");
    printk("  start_sector=%u total_sectors=%u\n", sb.fs_start_sector, sb.fs_total_sectors);
    printk("  block_size=%u sectors_per_block=%u\n", sb.block_size, sb.sectors_per_block);

    printk("  inode: used=%u free=%u total=%u\n", used_inodes, free_inodes, total_inodes);
    printk("  data blocks: used=%u free=%u total=%u\n", used_blocks, free_blocks, total_blocks);


    return 0;
}
//加载超级块
static int fs_load_sb(superblock_t *sb)
{
    memset(sec_buf, 0, sizeof(sec_buf));
    fs_read(sec_buf, 1, FS_START_SECTOR);
    memcpy((void *)sb, sec_buf, sizeof(*sb));

    if (sb->magic != SUPERBLOCK_MAGIC) {
        printk("[FS] no filesystem, please mkfs first.\n");
        return -1;
    }
    return 0;
}

//文件系统初始化入口
void fs_init(void)
{
    superblock_t sb;
    int ok = fs_load_sb(&sb);

    // 初始化运行时状态
    fs_cwd_ino = 0;
    memset(fdesc_array, 0, sizeof(fdesc_array));

    if (ok == 0) {
        printk("[FS] found existing filesystem, skip mkfs.\n");
        return;
    }

    printk("[FS] no filesystem found, auto mkfs...\n");
    do_mkfs(1);   // force=1，自动建新文件系统
}

//从 inode 表读取某个 inode
static int read_inode(const superblock_t *sb, uint32_t ino, inode_t *out)
{
    uint32_t byte_off = ino * sb->inode_entry_size;
    uint32_t sec_off  = byte_off / FS_SECTOR_SIZE;
    uint32_t in_sec   = byte_off % FS_SECTOR_SIZE;

    uint32_t abs_sec = sb->fs_start_sector + sb->inode_table_offset + sec_off;

    uint32_t need = (in_sec + sb->inode_entry_size + FS_SECTOR_SIZE - 1) / FS_SECTOR_SIZE;
    if (need > 2) need = 2;

    fs_read(inode_buf, need, abs_sec);
    memcpy((void *)out, inode_buf + in_sec, sizeof(inode_t));
    return 0;
}

//在某个目录里按名字找inode
static int dir_lookup(const superblock_t *sb, uint32_t dir_ino, const char *name, uint32_t *out_ino)
{
    inode_t dir;
    if (read_inode(sb, dir_ino, &dir) < 0) return -1;
    if (dir.type != INODE_TYPE_DIR) return -1;

    uint32_t nentry = dir.size / sizeof(dentry_t);
    uint32_t per_blk = FS_BLOCK_SIZE / sizeof(dentry_t);
    uint32_t need_blks = (dir.size + FS_BLOCK_SIZE - 1) / FS_BLOCK_SIZE;

    for (uint32_t bi = 0; bi < need_blks && bi < NDIRECT; bi++) {
        uint32_t block_id = dir.direct_addrs[bi];  // 注意：这是 block-id，不是扇区号
        uint32_t abs_sec  = data_block_to_abs_sector(sb, block_id);

        fs_read(blk_buf, sb->sectors_per_block, abs_sec);
        dentry_t *de = (dentry_t *)blk_buf;

        uint32_t base = bi * per_blk;
        uint32_t end  = base + per_blk;
        if (end > nentry) end = nentry;

        for (uint32_t i = base; i < end; i++) {
            uint32_t idx = i - base;
            if (de[idx].name[0] == '\0') continue;
            if (strncmp(de[idx].name, name, FS_NAME_LEN) == 0) {
                *out_ino = de[idx].inode_no;
                return 0;
            }
        }
    }
    return -1;
}
//从路径里取下一个组件名
static const char *path_next_comp(const char *p, char comp[FS_NAME_LEN])
{
    while (*p == '/') p++;
    if (*p == '\0') {
        comp[0] = '\0';
        return p;
    }
    int i = 0;
    while (*p != '\0' && *p != '/') {
        if (i < FS_NAME_LEN - 1) comp[i++] = *p;
        p++;
    }
    comp[i] = '\0';
    return p;
}
//把一个路径解析成最终inode号
static int path_resolve_inode(const superblock_t *sb, const char *path, uint32_t *out_ino)
{
    if (!path || path[0] == '\0') return -1;
    if (!strcmp(path, "/")) { *out_ino = 0; return 0; }

    uint32_t cur = (path[0] == '/') ? 0 : fs_cwd_ino;
    const char *p = path;
    char comp[FS_NAME_LEN];

    while (1) {
        p = path_next_comp(p, comp);
        if (comp[0] == '\0') break;

        if (!strcmp(comp, ".")) continue;
        if (!strcmp(comp, "..")) {
            uint32_t up;
            if (dir_lookup(sb, cur, "..", &up) < 0) cur = 0;
            else cur = up;
            continue;
        }

        uint32_t nxt;
        if (dir_lookup(sb, cur, comp, &nxt) < 0) return -1;
        cur = nxt;
    }
    *out_ino = cur;
    return 0;
}
//把路径拆成父路径 + 最后一级名字
static int split_path(const char *path, char parent[256], char name[FS_NAME_LEN])
{
    if (!path || path[0] == '\0') return -1;

    // strip trailing slashes
    int len = (int)strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;

    int last = -1;
    for (int i = 0; i < len; i++) if (path[i] == '/') last = i;

    if (last < 0) {
        parent[0] = '\0';
        strncpy(name, path, FS_NAME_LEN);
        name[FS_NAME_LEN - 1] = '\0';
        return 0;
    }

    if (last == 0) {
        // "/name"
        parent[0] = '/'; parent[1] = '\0';
    } else {
        memcpy(parent, path, last);
        parent[last] = '\0';
    }

    int nlen = len - last - 1;
    if (nlen <= 0) return -1;
    memset(name, 0, FS_NAME_LEN);
    int cpy = (nlen < FS_NAME_LEN - 1) ? nlen : (FS_NAME_LEN - 1);
    memcpy(name, path + last + 1, cpy);
    name[cpy] = '\0';
    return 0;
}
//得到父目录 inode + 最后名字
static int resolve_parent_dir(const superblock_t *sb, const char *path,
                              uint32_t *out_parent_ino, char out_name[FS_NAME_LEN])
{
    char parent_path[256];
    if (split_path(path, parent_path, out_name) < 0) return -1;
    if (out_name[0] == '\0' || !strcmp(out_name, ".") || !strcmp(out_name, "..")) return -1;

    if (parent_path[0] == '\0') { *out_parent_ino = fs_cwd_ino; return 0; }
    if (!strcmp(parent_path, "/")) { *out_parent_ino = 0; return 0; }
    return path_resolve_inode(sb, parent_path, out_parent_ino);
}
//改变当前工作目录
int do_cd(char *path)
{
    // TODO [P6-task1]: Implement do_cd
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }

    // 起点：绝对路径从 root 开始，相对路径从 cwd 开始
    uint32_t cur = (path[0] == '/') ? 0 : fs_cwd_ino;

    const char *p = path;
    char comp[FS_NAME_LEN];

    while (1) {
        p = path_next_comp(p, comp);
        if (comp[0] == '\0') break;

        if (!strcmp(comp, ".")) {
            continue;
        }
        if (!strcmp(comp, "..")) {
            // 用目录里的 ".." 去找父目录（root 的 .. 指向自己）
            uint32_t parent;
            if (dir_lookup(&sb, cur, "..", &parent) < 0) {
                // 找不到就退回 root，避免卡死
                cur = 0;
            } else {
                cur = parent;
            }
            continue;
        }

        // 普通名字：在当前目录里找
        uint32_t nxt;
        if (dir_lookup(&sb, cur, comp, &nxt) < 0) {
            printk("[FS] cd: no such dir: %s\n", comp);
            return -1;
        }

        // 确保目标是目录
        inode_t ino;
        read_inode(&sb, nxt, &ino);
        if (ino.type != INODE_TYPE_DIR) {
            printk("[FS] cd: not a directory: %s\n", comp);
            return -1;
        }
        cur = nxt;
    }

    fs_cwd_ino = cur;
    return 0;
}
//在inode位图里找一个空闲inode并标记已占用
static int alloc_inode(const superblock_t *sb, uint32_t *out_ino)
{
    uint32_t inode_map_abs = sb->fs_start_sector + sb->inode_map_offset;

    for (uint32_t s = 0; s < sb->inode_map_sectors; s++) {
        fs_read(sec_buf, 1, inode_map_abs + s);

        for (uint32_t byte = 0; byte < FS_SECTOR_SIZE; byte++) {
            if (sec_buf[byte] == 0xFF) continue; // all used
            for (int b = 0; b < 8; b++) {
                uint32_t bit = s * FS_SECTOR_SIZE * 8 + byte * 8 + b;
                if (bit >= sb->inode_count) break;
                if (((sec_buf[byte] >> b) & 1) == 0) {
                    // mark used
                    sec_buf[byte] |= (1u << b);
                    fs_write(sec_buf, 1, inode_map_abs + s);
                    *out_ino = bit;
                    return 0;
                }
            }
        }
    }
    return -1;
}
//在数据块位图里找一个空闲数据块并标记已占用
static int alloc_data_block(const superblock_t *sb, uint32_t *out_block_id)
{
    uint32_t total_blocks = sb->data_sectors / sb->sectors_per_block;
    uint32_t bmap_abs = sb->fs_start_sector + sb->block_map_offset;

    for (uint32_t s = 0; s < sb->block_map_sectors; s++) {
        fs_read(sec_buf, 1, bmap_abs + s);

        for (uint32_t byte = 0; byte < FS_SECTOR_SIZE; byte++) {
            if (sec_buf[byte] == 0xFF) continue;
            for (int b = 0; b < 8; b++) {
                uint32_t bit = s * FS_SECTOR_SIZE * 8 + byte * 8 + b;
                if (bit >= total_blocks) break;
                if (((sec_buf[byte] >> b) & 1) == 0) {
                    sec_buf[byte] |= (1u << b);
                    fs_write(sec_buf, 1, bmap_abs + s);
                    *out_block_id = bit; // block-id within data region
                    return 0;
                }
            }
        }
    }
    return -1;
}
//把一个inode结构写到磁盘inode table的对应位置
static int write_inode(const superblock_t *sb, uint32_t ino, const inode_t *in)
{
    uint32_t byte_off = ino * sb->inode_entry_size;
    uint32_t sec_off  = byte_off / FS_SECTOR_SIZE;
    uint32_t in_sec   = byte_off % FS_SECTOR_SIZE;

    uint32_t abs_sec = sb->fs_start_sector + sb->inode_table_offset + sec_off;

    // read-modify-write the sector (inode_t=128 fits within one sector in our layout)
    fs_read(sec_buf, 1, abs_sec);
    memcpy(sec_buf + in_sec, (void *)in, sizeof(inode_t));
    fs_write(sec_buf, 1, abs_sec);
    return 0;
}
//往某个目录里追加一个目录项
static int dir_append_dentry(const superblock_t *sb,uint32_t parent_ino,const char *name,
                             uint32_t child_ino)
{
    inode_t parent;
    if (read_inode(sb, parent_ino, &parent) < 0) return -1;
    if (parent.type != INODE_TYPE_DIR) return -1;

    uint32_t entry_sz   = sizeof(dentry_t);
    uint32_t per_blk    = FS_BLOCK_SIZE / entry_sz;
    uint32_t nentry     = parent.size / entry_sz;
    uint32_t blk_idx    = nentry / per_blk;
    uint32_t off_in_blk = nentry % per_blk;

    if (blk_idx >= NDIRECT) {
        printk("[FS] dir_append: directory too large (NDIRECT limit)\n");
        return -1;
    }

    uint32_t bid = parent.direct_addrs[blk_idx];
    // 如果这个目录块还没分配：需要分配（root 的第 0 块是固定 block-id 0）
    if (bid == 0) {
        if (parent_ino == 0 && blk_idx == 0) {
            // root 的数据块固定为 data block 0
            bid = 0;
        } else {
            uint32_t new_bid;
            if (alloc_data_block(sb, &new_bid) < 0) return -1;
            bid = new_bid;
            parent.direct_addrs[blk_idx] = bid;

            // 新块清零
            memset(blk_buf, 0, FS_BLOCK_SIZE);
            fs_write(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, bid));

            // 元数据落盘
            write_inode(sb, parent_ino, &parent);
        }
    }
    if (bid == 0 && !(parent_ino == 0 && blk_idx == 0)) {
        printk("[FS] dir_append: bad dir block (bid=0)\n");
        return -1;
    }

    uint32_t abs_sec = data_block_to_abs_sector(sb, bid);
    fs_read(blk_buf, sb->sectors_per_block, abs_sec);

    dentry_t *de = (dentry_t *)blk_buf;
    memset(&de[off_in_blk], 0, sizeof(dentry_t));
    strncpy(de[off_in_blk].name, name, FS_NAME_LEN);
    de[off_in_blk].name[FS_NAME_LEN - 1] = '\0';
    de[off_in_blk].inode_no = child_ino;

    fs_write(blk_buf, sb->sectors_per_block, abs_sec);

    parent.size += entry_sz;
    write_inode(sb, parent_ino, &parent);
    return 0;
}
//创建目录
int do_mkdir(char *path)
{
    // TODO [P6-task1]: Implement do_mkdir
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    if (path == NULL || path[0] == '\0') return -1;
    char parent_path[256];
    char name[FS_NAME_LEN];
    if (split_path(path, parent_path, name) < 0) return -1;

    if (name[0] == '\0' || !strcmp(name, ".") || !strcmp(name, "..")) {
        printk("[FS] mkdir: invalid name\n");
        return -1;
    }
    uint32_t parent_ino;
    if (parent_path[0] == '\0') {
        // relative: parent is cwd
        parent_ino = fs_cwd_ino;
    } else if (!strcmp(parent_path, "/")) {
        parent_ino = 0;
    } else {
        // reuse cd-like resolution: walk components
        uint32_t cur = (parent_path[0] == '/') ? 0 : fs_cwd_ino;
        const char *p = parent_path;
        char comp[FS_NAME_LEN];

        while (1) {
            p = path_next_comp(p, comp);
            if (comp[0] == '\0') break;
            if (!strcmp(comp, ".")) continue;

            if (!strcmp(comp, "..")) {
                uint32_t up;
                if (dir_lookup(&sb, cur, "..", &up) < 0) { cur = 0; }
                else cur = up;
                continue;
            }

            uint32_t nxt;
            if (dir_lookup(&sb, cur, comp, &nxt) < 0) {
                printk("[FS] mkdir: parent path not found: %s\n", comp);
                return -1;
            }

            inode_t t;
            read_inode(&sb, nxt, &t);
            if (t.type != INODE_TYPE_DIR) {
                printk("[FS] mkdir: parent component not dir: %s\n", comp);
                return -1;
            }
            cur = nxt;
        }
        parent_ino = cur;
    }
    uint32_t tmp;
    if (dir_lookup(&sb, parent_ino, name, &tmp) == 0) {
        printk("[FS] mkdir: already exists: %s\n", name);
        return -1;
    }
    uint32_t new_ino;
    if (alloc_inode(&sb, &new_ino) < 0) {
        printk("[FS] mkdir: no free inode\n");
        return -1;
    }

    uint32_t new_bid;
    if (alloc_data_block(&sb, &new_bid) < 0) {
        printk("[FS] mkdir: no free data block\n");
        return -1;
    }
    inode_t nd;
    memset(&nd, 0, sizeof(nd));
    nd.type  = INODE_TYPE_DIR;
    nd.mode  = 0;
    nd.nlink = 2; // "." and ".."
    nd.size  = 2 * sizeof(dentry_t);
    nd.direct_addrs[0] = new_bid;

    write_inode(&sb, new_ino, &nd);
    memset(blk_buf, 0, sizeof(blk_buf));
    dentry_t *de = (dentry_t *)blk_buf;

    memset(&de[0], 0, sizeof(dentry_t));
    strncpy(de[0].name, ".", FS_NAME_LEN);
    de[0].inode_no = new_ino;

    memset(&de[1], 0, sizeof(dentry_t));
    strncpy(de[1].name, "..", FS_NAME_LEN);
    de[1].inode_no = parent_ino;

    uint32_t abs_sec = data_block_to_abs_sector(&sb, new_bid);
    fs_write(blk_buf, sb.sectors_per_block, abs_sec);
    if (dir_append_dentry(&sb, parent_ino, name, new_ino) < 0) {
        printk("[FS] mkdir: failed to append to parent\n");
        return -1;
    }
    inode_t p;
    if (read_inode(&sb, parent_ino, &p) < 0) return -1;
    p.nlink++;
    write_inode(&sb, parent_ino, &p);
    return 0;
}
//释放一个 inode
static int free_inode_bit(const superblock_t *sb, uint32_t ino)
{
    if (ino >= sb->inode_count) return -1;

    uint32_t bit = ino;
    uint32_t sec_idx = bit / (FS_SECTOR_SIZE * 8);
    uint32_t bit_in_sec = bit % (FS_SECTOR_SIZE * 8);

    uint32_t abs = sb->fs_start_sector + sb->inode_map_offset + sec_idx;
    fs_read(sec_buf, 1, abs);
    bit_clear_u8(sec_buf, bit_in_sec);
    fs_write(sec_buf, 1, abs);
    return 0;
}
//目录查找,给出删除用的索引位置
static int dir_find_index(const superblock_t *sb, uint32_t dir_ino,
                          const char *name, uint32_t *out_idx, uint32_t *out_ino)
{
    inode_t dir;
    if (read_inode(sb, dir_ino, &dir) < 0) return -1;
    if (dir.type != INODE_TYPE_DIR) return -1;

    uint32_t nentry = dir.size / sizeof(dentry_t);
    uint32_t per_blk = FS_BLOCK_SIZE / sizeof(dentry_t);
    uint32_t need_blks = (dir.size + FS_BLOCK_SIZE - 1) / FS_BLOCK_SIZE;
    if (need_blks > NDIRECT) need_blks = NDIRECT;

    for (uint32_t bi = 0; bi < need_blks; bi++) {
        uint32_t bid = dir.direct_addrs[bi];
        uint32_t abs = data_block_to_abs_sector(sb, bid);

        fs_read(blk_buf, sb->sectors_per_block, abs);
        dentry_t *de = (dentry_t *)blk_buf;

        uint32_t base = bi * per_blk;
        uint32_t end  = base + per_blk;
        if (end > nentry) end = nentry;

        for (uint32_t i = base; i < end; i++) {
            uint32_t off = i - base;
            if (de[off].name[0] == '\0') continue;
            if (strncmp(de[off].name, name, FS_NAME_LEN) == 0) {
                if (out_idx) *out_idx = i;
                if (out_ino) *out_ino = de[off].inode_no;
                return 0;
            }
        }
    }
    return -1;
}

//删除 parent 目录中的第 idx 个 dentry（用最后一个覆盖），并更新 parent inode；必要时释放尾部多余的数据块
static int dir_remove_at(const superblock_t *sb, uint32_t parent_ino, uint32_t idx)
{
    inode_t parent;
    if (read_inode(sb, parent_ino, &parent) < 0) return -1;
    if (parent.type != INODE_TYPE_DIR) return -1;

    uint32_t entry_sz = sizeof(dentry_t);
    uint32_t nentry = parent.size / entry_sz;
    if (nentry == 0 || idx >= nentry) return -1;

    uint32_t last_idx = nentry - 1;
    uint32_t per_blk  = FS_BLOCK_SIZE / entry_sz;

    uint32_t idx_blk  = idx / per_blk;
    uint32_t idx_off  = idx % per_blk;
    uint32_t last_blk = last_idx / per_blk;
    uint32_t last_off = last_idx % per_blk;

    // 读 last entry
    uint32_t last_bid = parent.direct_addrs[last_blk];
    uint32_t last_abs = data_block_to_abs_sector(sb, last_bid);
    fs_read(blk_buf, sb->sectors_per_block, last_abs);
    dentry_t *last_de = (dentry_t *)blk_buf;
    dentry_t last_ent = last_de[last_off];

    // 写回到 idx 位置（如果 idx==last_idx，就相当于删除最后一个）
    uint32_t idx_bid = parent.direct_addrs[idx_blk];
    uint32_t idx_abs = data_block_to_abs_sector(sb, idx_bid);
    fs_read(blk_buf, sb->sectors_per_block, idx_abs);
    dentry_t *idx_de = (dentry_t *)blk_buf;

    if (idx != last_idx) {
        idx_de[idx_off] = last_ent;
    }
    // 清空最后一个位置
    if (idx_blk == last_blk) {
        // 同一个块：在 idx_abs 这份 buf 上同时清 last
        idx_de[last_off].name[0] = '\0';
        idx_de[last_off].inode_no = 0;
        fs_write(blk_buf, sb->sectors_per_block, idx_abs);
    } else {
        // 不同块：写 idx 块
        fs_write(blk_buf, sb->sectors_per_block, idx_abs);
        // 再清 last 块
        fs_read(blk_buf, sb->sectors_per_block, last_abs);
        last_de = (dentry_t *)blk_buf;
        last_de[last_off].name[0] = '\0';
        last_de[last_off].inode_no = 0;
        fs_write(blk_buf, sb->sectors_per_block, last_abs);
    }

    // 更新 parent.size
    parent.size -= entry_sz;
    // 如果尾部块变成完全不用了，可以释放
    uint32_t old_need = (nentry * entry_sz + FS_BLOCK_SIZE - 1) / FS_BLOCK_SIZE;
    uint32_t new_need = (parent.size + FS_BLOCK_SIZE - 1) / FS_BLOCK_SIZE;
    if (parent.size == 0) new_need = 0;

    if (new_need < old_need) {
        for (uint32_t bi = new_need; bi < old_need; bi++) {
            uint32_t bid = parent.direct_addrs[bi];
            free_block_bit(sb, bid);
            parent.direct_addrs[bi] = 0;
        }
    }

    write_inode(sb, parent_ino, &parent);
    return 0;
}

//删除一个空目录
int do_rmdir(char *path)
{
    // TODO [P6-task1]: Implement do_rmdir
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    if (path == NULL || path[0] == '\0') return -1;
    if (!strcmp(path, "/")) {
        printk("[FS] rmdir: cannot remove root\n");
        return -1;
    }

    // split path -> parent path + name
    char parent_path[256];
    char name[FS_NAME_LEN];
    if (split_path(path, parent_path, name) < 0) return -1;

    if (name[0] == '\0' || !strcmp(name, ".") || !strcmp(name, "..")) {
        printk("[FS] rmdir: invalid target\n");
        return -1;
    }
    // resolve parent inode (同 mkdir 的方式)
    uint32_t parent_ino;
    if (parent_path[0] == '\0') {
        parent_ino = fs_cwd_ino;
    } else if (!strcmp(parent_path, "/")) {
        parent_ino = 0;
    } else {
        uint32_t cur = (parent_path[0] == '/') ? 0 : fs_cwd_ino;
        const char *p = parent_path;
        char comp[FS_NAME_LEN];

        while (1) {
            p = path_next_comp(p, comp);
            if (comp[0] == '\0') break;

            if (!strcmp(comp, ".")) continue;
            if (!strcmp(comp, "..")) {
                uint32_t up;
                if (dir_lookup(&sb, cur, "..", &up) < 0) cur = 0;
                else cur = up;
                continue;
            }

            uint32_t nxt;
            if (dir_lookup(&sb, cur, comp, &nxt) < 0) {
                printk("[FS] rmdir: parent path not found: %s\n", comp);
                return -1;
            }
            inode_t t;
            read_inode(&sb, nxt, &t);
            if (t.type != INODE_TYPE_DIR) {
                printk("[FS] rmdir: parent component not dir: %s\n", comp);
                return -1;
            }
            cur = nxt;
        }
        parent_ino = cur;
    }
    // find target in parent directory
    uint32_t idx, target_ino;
    if (dir_find_index(&sb, parent_ino, name, &idx, &target_ino) < 0) {
        printk("[FS] rmdir: no such directory: %s\n", name);
        return -1;
    }

    if (target_ino == 0) {
        printk("[FS] rmdir: cannot remove root\n");
        return -1;
    }

    inode_t target;
    read_inode(&sb, target_ino, &target);
    if (target.type != INODE_TYPE_DIR) {
        printk("[FS] rmdir: not a directory: %s\n", name);
        return -1;
    }
    if (target.size != 2 * sizeof(dentry_t)) {
        printk("[FS] rmdir: directory not empty: %s\n", name);
        return -1;
    }

    if (dir_remove_at(&sb, parent_ino, idx) < 0) {
        printk("[FS] rmdir: failed to remove entry from parent\n");
        return -1;
    }
    inode_t p;
    if (read_inode(&sb, parent_ino, &p) < 0) return -1;
    if (p.nlink > 0) p.nlink--;
    write_inode(&sb, parent_ino, &p);
    free_inode_data_blocks_all(&sb, &target);
    free_inode_bit(&sb, target_ino);

    inode_t zero;
    memset(&zero, 0, sizeof(zero));
    write_inode(&sb, target_ino, &zero);

    return 0;
}

//列目录或显示文件信息
int do_ls(char *path, int option)
{
    // TODO [P6-task1]: Implement do_ls
    // Note: argument 'option' serves for 'ls -l' in A-core
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;
    uint32_t target_ino;

    if (path == NULL || path[0] == '\0') {
        target_ino = fs_cwd_ino;
    } else if (!strcmp(path, "/")) {
        target_ino = 0;
    } else {
        uint32_t cur = (path[0] == '/') ? 0 : fs_cwd_ino;
        const char *p = path;
        char comp[FS_NAME_LEN];

        while (1) {
            p = path_next_comp(p, comp);
            if (comp[0] == '\0') break;

            if (!strcmp(comp, ".")) continue;
            if (!strcmp(comp, "..")) {
                uint32_t up;
                if (dir_lookup(&sb, cur, "..", &up) < 0) cur = 0;
                else cur = up;
                continue;
            }

            uint32_t nxt;
            if (dir_lookup(&sb, cur, comp, &nxt) < 0) {
                printk("[FS] ls: no such file or directory: %s\n", comp);
                return -1;
            }
            cur = nxt;
        }
        target_ino = cur;
    }

    inode_t ino;
    read_inode(&sb, target_ino, &ino);

    // If target is a file: just print itself
    if (ino.type == INODE_TYPE_FILE) {
        if (option) {
            printk("FILE  ino=%u  nlink=%u  size=%u\n", target_ino, ino.nlink, ino.size);

        } else {
            printk("file\n");
        }
        return 0;
    }

    if (ino.type != INODE_TYPE_DIR) {
        printk("[FS] ls: invalid inode type\n");
        return -1;
    }

    uint32_t nentry = ino.size / sizeof(dentry_t);
    uint32_t per_blk = FS_BLOCK_SIZE / sizeof(dentry_t);
    uint32_t need_blks = (ino.size + FS_BLOCK_SIZE - 1) / FS_BLOCK_SIZE;
    if (need_blks > NDIRECT) need_blks = NDIRECT;

    for (uint32_t bi = 0; bi < need_blks; bi++) {
        uint32_t bid = ino.direct_addrs[bi];              // block-id
        uint32_t abs = data_block_to_abs_sector(&sb, bid);
        fs_read(blk_buf, sb.sectors_per_block, abs);

        dentry_t *de = (dentry_t *)blk_buf;

        uint32_t base = bi * per_blk;
        uint32_t end  = base + per_blk;
        if (end > nentry) end = nentry;

        for (uint32_t i = base; i < end; i++) {
            uint32_t off = i - base;
            if (de[off].name[0] == '\0') continue;

            if (!option) {
                // plain: just names
                printk("%s  ", de[off].name);
            } else {
                // -l: show inode + type + size
                inode_t child;
                read_inode(&sb, de[off].inode_no, &child);
                const char *t = (child.type == INODE_TYPE_DIR) ? "DIR " :
                                (child.type == INODE_TYPE_FILE) ? "FILE" : "UNKN";
                printk("%s  ino=%u  nlink=%u  size=%u  %s\n",
                    t, de[off].inode_no, child.nlink, child.size, de[off].name);

            }
        }
    }

    if (!option) printk("\n");
    return 0;
}
//在全局数组fdesc_array[NUM_FDESCS]里找一个没用的槽位
static int fdesc_alloc(uint32_t inode_no, int mode)
{
    for (int i = 0; i < NUM_FDESCS; i++) {
        if (!fdesc_array[i].used) {
            memset(&fdesc_array[i], 0, sizeof(fdesc_t));
            fdesc_array[i].used = 1;
            fdesc_array[i].mode = (uint8_t)mode;
            fdesc_array[i].inode_no = inode_no;
            fdesc_array[i].rpos = 0;
            fdesc_array[i].wpos = 0;
            return i;
        }
    }
    return -1;
}
//关闭fd
static int fdesc_free(int fd)
{
    if (fd < 0 || fd >= NUM_FDESCS) return -1;
    memset(&fdesc_array[fd], 0, sizeof(fdesc_t));
    return 0;
}

//打开文件
int do_open(char *path, int mode)
{
    // TODO [P6-task2]: Implement do_open
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;
    if (!path || path[0] == '\0') return -1;
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR) return -1;

    char parent_path[256];
    char name[FS_NAME_LEN];
    if (split_path(path, parent_path, name) < 0) return -1;
    if (name[0] == '\0' || !strcmp(name, ".") || !strcmp(name, "..")) return -1;

    uint32_t parent_ino;
    if (parent_path[0] == '\0') parent_ino = fs_cwd_ino;
    else if (!strcmp(parent_path, "/")) parent_ino = 0;
    else {
        uint32_t cur = (parent_path[0] == '/') ? 0 : fs_cwd_ino;
        const char *p = parent_path;
        char comp[FS_NAME_LEN];
        while (1) {
            p = path_next_comp(p, comp);
            if (comp[0] == '\0') break;
            if (!strcmp(comp, ".")) continue;
            if (!strcmp(comp, "..")) {
                uint32_t up;
                if (dir_lookup(&sb, cur, "..", &up) < 0) cur = 0;
                else cur = up;
                continue;
            }
            uint32_t nxt;
            if (dir_lookup(&sb, cur, comp, &nxt) < 0) return -1;
            inode_t t; read_inode(&sb, nxt, &t);
            if (t.type != INODE_TYPE_DIR) return -1;
            cur = nxt;
        }
        parent_ino = cur;
    }

    uint32_t ino;
    if (dir_lookup(&sb, parent_ino, name, &ino) < 0) {
        // 不存在：只有可写打开才创建
        if (mode == O_RDONLY) return -1;

        uint32_t new_ino;
        if (alloc_inode(&sb, &new_ino) < 0) return -1;

        inode_t nf;
        memset(&nf, 0, sizeof(nf));
        nf.type  = INODE_TYPE_FILE;
        nf.nlink = 1;
        nf.size  = 0;
        write_inode(&sb, new_ino, &nf);

        if (dir_append_dentry(&sb, parent_ino, name, new_ino) < 0) return -1;
        ino = new_ino;
    } else {
        inode_t t; read_inode(&sb, ino, &t);
        if (t.type != INODE_TYPE_FILE) return -1;
    }

    return fdesc_alloc(ino, mode);
}

//块分配与清零
static int alloc_and_clear_block(const superblock_t *sb, uint32_t *out_bid)
{
    uint32_t bid;
    if (alloc_data_block(sb, &bid) < 0) return -1;

    memset(zero_blk, 0, FS_BLOCK_SIZE);
    fs_write(zero_blk, sb->sectors_per_block, data_block_to_abs_sector(sb, bid));

    *out_bid = bid;
    return 0;
}


// 读写一个间接块中的第 idx 项（块里是 uint32_t 数组）
static int indir_get(const superblock_t *sb, uint32_t indir_bid, uint32_t idx, uint32_t *out)
{
    fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, indir_bid));
    uint32_t *a = (uint32_t *)blk_buf;
    *out = a[idx];
    return 0;
}

static int indir_set(const superblock_t *sb, uint32_t indir_bid, uint32_t idx, uint32_t val)
{
    fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, indir_bid));
    uint32_t *a = (uint32_t *)blk_buf;
    a[idx] = val;
    fs_write(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, indir_bid));
    return 0;
}
//文件第fblk块对应哪个数据块
static int file_get_data_bid(const superblock_t *sb, inode_t *ino, uint32_t ino_no,
                             uint32_t fblk, int alloc, uint32_t *out_bid)
{
    // direct
    if (fblk < NDIRECT) {
        uint32_t *p = &ino->direct_addrs[fblk];
        if (*p == 0 && alloc) {
            if (alloc_and_clear_block(sb, p) < 0) return -1;
            write_inode(sb, ino_no, ino);
        }
        *out_bid = *p;
        return 0;
    }

    fblk -= NDIRECT;

    // indirect1
    if (fblk < NINDIR) {
        if (ino->indirect1 == 0) {
            if (!alloc) { *out_bid = 0; return 0; }
            if (alloc_and_clear_block(sb, &ino->indirect1) < 0) return -1;
            write_inode(sb, ino_no, ino);
        }
        uint32_t bid;
        indir_get(sb, ino->indirect1, fblk, &bid);
        if (bid == 0 && alloc) {
            if (alloc_and_clear_block(sb, &bid) < 0) return -1;
            indir_set(sb, ino->indirect1, fblk, bid);
        }
        *out_bid = bid;
        return 0;
    }

    fblk -= NINDIR;
    // indirect2: idx1 -> a block of pointers to indirect1 blocks
    uint32_t cap2 = NINDIR * NINDIR;
    if (fblk < cap2) {
        uint32_t i1 = fblk / NINDIR;
        uint32_t i2 = fblk % NINDIR;

        if (ino->indirect2 == 0) {
            if (!alloc) { *out_bid = 0; return 0; }
            if (alloc_and_clear_block(sb, &ino->indirect2) < 0) return -1;
            write_inode(sb, ino_no, ino);
        }

        // 读二级表（用 blk_buf）
        fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, ino->indirect2));
        uint32_t *lv2 = (uint32_t *)blk_buf;
        uint32_t lv1_bid = lv2[i1];

        if (lv1_bid == 0) {
            if (!alloc) { *out_bid = 0; return 0; }
            if (alloc_and_clear_block(sb, &lv1_bid) < 0) return -1;
            lv2[i1] = lv1_bid;
            fs_write(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, ino->indirect2));
        }

        // 读一级表（用 blk_buf2）
        fs_read(blk_buf2, sb->sectors_per_block, data_block_to_abs_sector(sb, lv1_bid));
        uint32_t *lv1 = (uint32_t *)blk_buf2;
        uint32_t bid = lv1[i2];

        if (bid == 0 && alloc) {
            if (alloc_and_clear_block(sb, &bid) < 0) return -1;
            lv1[i2] = bid;
            fs_write(blk_buf2, sb->sectors_per_block, data_block_to_abs_sector(sb, lv1_bid));
        }

        *out_bid = bid;
        return 0;
    }

    // indirect3
    fblk -= cap2;
    uint64_t cap3 = (uint64_t)NINDIR * NINDIR * NINDIR;
    if ((uint64_t)fblk < cap3) {
        uint32_t i1 = fblk / (NINDIR * NINDIR);
        uint32_t rem = fblk % (NINDIR * NINDIR);
        uint32_t i2 = rem / NINDIR;
        uint32_t i3 = rem % NINDIR;

        if (ino->indirect3 == 0) {
            if (!alloc) { *out_bid = 0; return 0; }
            if (alloc_and_clear_block(sb, &ino->indirect3) < 0) return -1;
            write_inode(sb, ino_no, ino);
        }

        fs_read(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, ino->indirect3));
        uint32_t *lv3 = (uint32_t *)blk_buf;
        uint32_t lv2_bid = lv3[i1];

        if (lv2_bid == 0) {
            if (!alloc) { *out_bid = 0; return 0; }
            if (alloc_and_clear_block(sb, &lv2_bid) < 0) return -1;
            lv3[i1] = lv2_bid;
            fs_write(blk_buf, sb->sectors_per_block, data_block_to_abs_sector(sb, ino->indirect3));
        }

        fs_read(blk_buf2, sb->sectors_per_block, data_block_to_abs_sector(sb, lv2_bid));
        uint32_t *lv2 = (uint32_t *)blk_buf2;
        uint32_t lv1_bid = lv2[i2];

        if (lv1_bid == 0) {
            if (!alloc) { *out_bid = 0; return 0; }
            if (alloc_and_clear_block(sb, &lv1_bid) < 0) return -1;
            lv2[i2] = lv1_bid;
            fs_write(blk_buf2, sb->sectors_per_block, data_block_to_abs_sector(sb, lv2_bid));
        }

        fs_read(blk_buf3, sb->sectors_per_block, data_block_to_abs_sector(sb, lv1_bid));
        uint32_t *lv1 = (uint32_t *)blk_buf3;
        uint32_t bid = lv1[i3];

        if (bid == 0 && alloc) {
            if (alloc_and_clear_block(sb, &bid) < 0) return -1;
            lv1[i3] = bid;
            fs_write(blk_buf3, sb->sectors_per_block, data_block_to_abs_sector(sb, lv1_bid));
        }

        *out_bid = bid;
        return 0;
    }

    return -1; 
}

//读文件
int do_read(int fd, char *buff, int length)
{
    // TODO [P6-task2]: Implement do_read

    if (fd < 0 || fd >= NUM_FDESCS || !fdesc_array[fd].used) return -1;
    if (length <= 0) return 0;

    fdesc_t *f = &fdesc_array[fd];
    if (f->mode != O_RDONLY && f->mode != O_RDWR) return -1;

    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    inode_t ino;
    read_inode(&sb, f->inode_no, &ino);
    if (ino.type != INODE_TYPE_FILE) return -1;
    if (f->rpos >= ino.size) return 0;

    uint32_t can = ino.size - f->rpos;
    if ((uint32_t)length > can) length = (int)can;

    int readn = 0;
    while (readn < length) {
        uint32_t pos = f->rpos;
        uint32_t fblk = pos / FS_BLOCK_SIZE;
        uint32_t blk_off = pos % FS_BLOCK_SIZE;

        int chunk = length - readn;
        int space = FS_BLOCK_SIZE - (int)blk_off;
        if (chunk > space) chunk = space;

        uint32_t bid = 0;
        if (file_get_data_bid(&sb, &ino, f->inode_no, fblk, 0, &bid) < 0) {
            break; // 超出支持范围
        }

        if (bid == 0) {
            // 空洞：读出全 0
            memset(buff + readn, 0, chunk);
        } else {
            uint32_t abs = data_block_to_abs_sector(&sb, bid);
            fs_read(blk_buf, sb.sectors_per_block, abs);
            memcpy(buff + readn, blk_buf + blk_off, chunk);
        }

        readn += chunk;
        f->rpos += chunk;
    }


    return readn;
}
//写文件
int do_write(int fd, char *buff, int length)
{
    // TODO [P6-task2]: Implement do_write
    if (fd < 0 || fd >= NUM_FDESCS || !fdesc_array[fd].used) return -1;
    if (length <= 0) return 0;

    fdesc_t *f = &fdesc_array[fd];
    if (f->mode != O_WRONLY && f->mode != O_RDWR) return -1;

    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    inode_t ino;
    read_inode(&sb, f->inode_no, &ino);
    if (ino.type != INODE_TYPE_FILE) return -1;

    int written = 0;
    while (written < length) {
        uint32_t pos = f->wpos;
        uint32_t fblk = pos / FS_BLOCK_SIZE;
        uint32_t blk_off = pos % FS_BLOCK_SIZE;

        int chunk = length - written;
        int space = FS_BLOCK_SIZE - (int)blk_off;
        if (chunk > space) chunk = space;

        uint32_t bid = 0;
        if (file_get_data_bid(&sb, &ino, f->inode_no, fblk, 1, &bid) < 0) {
            break;
        }
        if (bid == 0) break; // alloc=1 正常不该发生，防御一下

        uint32_t abs = data_block_to_abs_sector(&sb, bid);

        // 读-改-写（部分覆盖要先读）
        fs_read(blk_buf, sb.sectors_per_block, abs);
        memcpy(blk_buf + blk_off, buff + written, chunk);
        fs_write(blk_buf, sb.sectors_per_block, abs);

        written += chunk;
        f->wpos += chunk;

        if (f->wpos > ino.size) {
            ino.size = f->wpos;
            write_inode(&sb, f->inode_no, &ino);
        }
    }


    return written;
}

int do_close(int fd)
{
    // TODO [P6-task2]: Implement do_close
    return fdesc_free(fd);
}
//硬链接
int do_ln(char *src_path, char *dst_path)
{
    // TODO [P6-task2]: Implement do_ln
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    uint32_t src_ino;
    if (path_resolve_inode(&sb, src_path, &src_ino) < 0) return -1;

    inode_t src;
    read_inode(&sb, src_ino, &src);
    if (src.type != INODE_TYPE_FILE) return -1;

    uint32_t parent_ino;
    char name[FS_NAME_LEN];
    if (resolve_parent_dir(&sb, dst_path, &parent_ino, name) < 0) return -1;

    // dst must not exist
    uint32_t tmp;
    if (dir_lookup(&sb, parent_ino, name, &tmp) == 0) return -1;

    if (dir_append_dentry(&sb, parent_ino, name, src_ino) < 0) return -1;

    // nlink++
    src.nlink++;
    write_inode(&sb, src_ino, &src);
    return 0;
}

//删除文件
int do_rm(char *path)
{
    // TODO [P6-task2]: Implement do_rm
    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    uint32_t parent_ino;
    char name[FS_NAME_LEN];
    if (resolve_parent_dir(&sb, path, &parent_ino, name) < 0) return -1;

    uint32_t idx, target_ino;
    if (dir_find_index(&sb, parent_ino, name, &idx, &target_ino) < 0) return -1;

    inode_t t;
    read_inode(&sb, target_ino, &t);
    if (t.type != INODE_TYPE_FILE) return -1;

    if (dir_remove_at(&sb, parent_ino, idx) < 0) return -1;

    if (t.nlink > 0) t.nlink--;

    if (t.nlink > 0) {
        write_inode(&sb, target_ino, &t);
        return 0;
    }
    free_inode_data_blocks_all(&sb, &t);
    free_inode_bit(&sb, target_ino);

    inode_t zero;
    memset(&zero, 0, sizeof(zero));
    write_inode(&sb, target_ino, &zero);
    return 0;
}
//定位读写指针
int do_lseek(int fd, int offset, int whence)
{
    // TODO [P6-task2]: Implement do_lseek
    if (fd < 0 || fd >= NUM_FDESCS || !fdesc_array[fd].used) return -1;

    superblock_t sb;
    if (fs_load_sb(&sb) < 0) return -1;

    inode_t ino;
    read_inode(&sb, fdesc_array[fd].inode_no, &ino);
    if (ino.type != INODE_TYPE_FILE) return -1;

    long base;
    if (whence == SEEK_SET) base = 0;
    else if (whence == SEEK_CUR) base = (long)fdesc_array[fd].rpos;
    else if (whence == SEEK_END) base = (long)ino.size;
    else return -1;

    long np = base + (long)offset;
    if (np < 0) return -1;

    fdesc_array[fd].rpos = (uint32_t)np;
    fdesc_array[fd].wpos = (uint32_t)np;
    return (int)np;
}


