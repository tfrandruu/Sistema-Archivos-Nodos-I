#include "vfs.h"
#include <string.h>

bool read_block(FILE *fp, uint32_t block_idx, void *buffer) {
    if (fseek(fp, (long)block_idx * BLOCK_SIZE, SEEK_SET) != 0) return false;
    return fread(buffer, 1, BLOCK_SIZE, fp) == BLOCK_SIZE;
}

bool write_block(FILE *fp, uint32_t block_idx, const void *buffer) {
    if (fseek(fp, (long)block_idx * BLOCK_SIZE, SEEK_SET) != 0) return false;
    if (fwrite(buffer, 1, BLOCK_SIZE, fp) != BLOCK_SIZE) return false;
    fflush(fp);
    return true;
}

bool read_superblock(FILE *fp, Superbloque *sb) {
    if (!read_block(fp, 0, sb)) return false;
    return memcmp(sb->magic, MAGIC_STR, strlen(MAGIC_STR)) == 0 && sb->block_size == BLOCK_SIZE;
}

bool write_superblock(FILE *fp, const Superbloque *sb) {
    return write_block(fp, 0, sb);
}

bool read_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, Inodo *inodo) {
    if (inode_idx >= sb->total_inodes) return false;
    uint32_t inodes_per_block = BLOCK_SIZE / sizeof(Inodo); /* 16 */
    uint32_t block_idx = sb->inode_table_start + (inode_idx / inodes_per_block);
    uint32_t offset = (inode_idx % inodes_per_block) * sizeof(Inodo);

    uint8_t buf[BLOCK_SIZE];
    if (!read_block(fp, block_idx, buf)) return false;
    memcpy(inodo, buf + offset, sizeof(Inodo));
    return true;
}

bool write_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, const Inodo *inodo) {
    if (inode_idx >= sb->total_inodes) return false;
    uint32_t inodes_per_block = BLOCK_SIZE / sizeof(Inodo); /* 16 */
    uint32_t block_idx = sb->inode_table_start + (inode_idx / inodes_per_block);
    uint32_t offset = (inode_idx % inodes_per_block) * sizeof(Inodo);

    uint8_t buf[BLOCK_SIZE];
    if (!read_block(fp, block_idx, buf)) return false;
    memcpy(buf + offset, inodo, sizeof(Inodo));
    return write_block(fp, block_idx, buf);
}

bool read_dir_entry(FILE *fp, const Superbloque *sb, uint32_t entry_idx, EntradaDir *entry) {
    if (entry_idx >= sb->total_inodes) return false;
    uint32_t entries_per_block = BLOCK_SIZE / sizeof(EntradaDir); /* 32 */
    uint32_t block_idx = sb->root_dir_start + (entry_idx / entries_per_block);
    uint32_t offset = (entry_idx % entries_per_block) * sizeof(EntradaDir);

    uint8_t buf[BLOCK_SIZE];
    if (!read_block(fp, block_idx, buf)) return false;
    memcpy(entry, buf + offset, sizeof(EntradaDir));
    return true;
}

bool write_dir_entry(FILE *fp, const Superbloque *sb, uint32_t entry_idx, const EntradaDir *entry) {
    if (entry_idx >= sb->total_inodes) return false;
    uint32_t entries_per_block = BLOCK_SIZE / sizeof(EntradaDir); /* 32 */
    uint32_t block_idx = sb->root_dir_start + (entry_idx / entries_per_block);
    uint32_t offset = (entry_idx % entries_per_block) * sizeof(EntradaDir);

    uint8_t buf[BLOCK_SIZE];
    if (!read_block(fp, block_idx, buf)) return false;
    memcpy(buf + offset, entry, sizeof(EntradaDir));
    return write_block(fp, block_idx, buf);
}

int alloc_inode(FILE *fp, Superbloque *sb) {
    if (sb->free_inodes == 0) return -1;
    uint8_t bitmap[BLOCK_SIZE];
    if (!read_block(fp, sb->inode_bitmap_start, bitmap)) return -1;

    for (uint32_t i = 0; i < sb->total_inodes; i++) {
        uint32_t byte_idx = i / 8;
        uint8_t bit_mask = (uint8_t)(1U << (i % 8));
        if ((bitmap[byte_idx] & bit_mask) == 0) {
            bitmap[byte_idx] |= bit_mask;
            if (!write_block(fp, sb->inode_bitmap_start, bitmap)) return -1;
            sb->free_inodes--;
            return (int)i;
        }
    }
    return -1;
}

void free_inode(FILE *fp, Superbloque *sb, uint32_t inode_idx) {
    if (inode_idx >= sb->total_inodes) return;
    uint8_t bitmap[BLOCK_SIZE];
    if (!read_block(fp, sb->inode_bitmap_start, bitmap)) return;

    uint32_t byte_idx = inode_idx / 8;
    uint8_t bit_mask = (uint8_t)(1U << (inode_idx % 8));
    if (bitmap[byte_idx] & bit_mask) {
        bitmap[byte_idx] &= ~bit_mask;
        write_block(fp, sb->inode_bitmap_start, bitmap);
        sb->free_inodes++;
    }
}

uint32_t alloc_data_block(FILE *fp, Superbloque *sb) {
    if (sb->free_blocks == 0) return INVALID_BLOCK;
    uint32_t bitmap_blocks = sb->inode_table_start - sb->data_bitmap_start;
    uint8_t bitmap[BLOCK_SIZE];
    uint32_t bit_global = 0;

    for (uint32_t b = 0; b < bitmap_blocks; b++) {
        if (!read_block(fp, sb->data_bitmap_start + b, bitmap)) return INVALID_BLOCK;
        for (uint32_t byte_idx = 0; byte_idx < BLOCK_SIZE; byte_idx++) {
            if (bitmap[byte_idx] != 0xFF) {
                for (uint8_t bit = 0; bit < 8; bit++) {
                    if (bit_global >= sb->data_blocks_count) return INVALID_BLOCK;
                    uint8_t mask = (uint8_t)(1U << bit);
                    if ((bitmap[byte_idx] & mask) == 0) {
                        bitmap[byte_idx] |= mask;
                        if (!write_block(fp, sb->data_bitmap_start + b, bitmap)) return INVALID_BLOCK;
                        sb->free_blocks--;
                        uint32_t abs_block = sb->data_area_start + bit_global;
                        uint8_t zero[BLOCK_SIZE] = {0};
                        write_block(fp, abs_block, zero);
                        return abs_block;
                    }
                    bit_global++;
                }
            } else {
                bit_global += 8;
            }
        }
    }
    return INVALID_BLOCK;
}

void free_data_block(FILE *fp, Superbloque *sb, uint32_t abs_block_idx) {
    if (abs_block_idx == INVALID_BLOCK || abs_block_idx < sb->data_area_start) return;
    uint32_t rel_idx = abs_block_idx - sb->data_area_start;
    if (rel_idx >= sb->data_blocks_count) return;

    uint32_t bits_per_block = BLOCK_SIZE * 8; /* 8192 bits */
    uint32_t bmap_blk_offset = rel_idx / bits_per_block;
    uint32_t bit_in_blk = rel_idx % bits_per_block;
    uint32_t byte_idx = bit_in_blk / 8;
    uint8_t mask = (uint8_t)(1U << (bit_in_blk % 8));

    uint8_t bitmap[BLOCK_SIZE];
    uint32_t target_bmap_blk = sb->data_bitmap_start + bmap_blk_offset;
    if (!read_block(fp, target_bmap_blk, bitmap)) return;

    if (bitmap[byte_idx] & mask) {
        bitmap[byte_idx] &= ~mask;
        write_block(fp, target_bmap_blk, bitmap);
        sb->free_blocks++;
    }
}