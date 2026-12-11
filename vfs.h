#ifndef VFS_H
#define VFS_H

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>

#define BLOCK_SIZE 1024
#define PTR_SIZE 4
#define PTRS_PER_BLOCK (BLOCK_SIZE / PTR_SIZE)

#define NUM_DIRECT 10
#define MAX_INODES 128
#define MAX_FILENAME 28

#define MAGIC_STR "VFS_INODE_ESCOM"
#define INVALID_BLOCK 0xFFFFFFFFU
#define INVALID_INODE 0xFFFFFFFFU

#define MAX_FILE_BLOCKS (NUM_DIRECT + PTRS_PER_BLOCK + (PTRS_PER_BLOCK * PTRS_PER_BLOCK))
#define MAX_FILE_BYTES ((uint64_t)MAX_FILE_BLOCKS * BLOCK_SIZE)

typedef struct __attribute__((packed)) {
    char magic[16];
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t total_inodes;
    uint32_t free_blocks;
    uint32_t free_inodes;

    uint32_t inode_bitmap_start;
    uint32_t data_bitmap_start;
    uint32_t inode_table_start;
    uint32_t root_dir_start;
    uint32_t data_area_start;
    uint32_t data_blocks_count;

    uint8_t padding[1024 - 60];
} Superbloque;

typedef struct __attribute__((packed)) {
    uint8_t ocupado;
    uint8_t reservado[3];
    uint32_t tam_bytes;
    uint32_t bloques_datos;
    int64_t fecha_creacion;
    uint32_t directos[NUM_DIRECT];
    uint32_t indirecto_simple;
    uint32_t indirecto_doble;
} Inodo;

typedef struct __attribute__((packed)) {
    char nombre[MAX_FILENAME];
    uint32_t num_inodo;
} EntradaDir;

bool read_block(FILE *fp, uint32_t block_idx, void *buffer);
bool write_block(FILE *fp, uint32_t block_idx, const void *buffer);

bool read_superblock(FILE *fp, Superbloque *sb);
bool write_superblock(FILE *fp, const Superbloque *sb);

bool read_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, Inodo *inodo);
bool write_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, const Inodo *inodo);

bool read_dir_entry(FILE *fp, const Superbloque *sb, uint32_t entry_idx, EntradaDir *entry);
bool write_dir_entry(FILE *fp, const Superbloque *sb, uint32_t entry_idx, const EntradaDir *entry);

int alloc_inode(FILE *fp, Superbloque *sb);
void free_inode(FILE *fp, Superbloque *sb, uint32_t inode_idx);

uint32_t alloc_data_block(FILE *fp, Superbloque *sb);
void free_data_block(FILE *fp, Superbloque *sb, uint32_t abs_block_idx);

int cmd_formatear(const char *disk_path, uint32_t size_mb, bool force);
int cmd_copiar_rv(const char *disk_path, const char *src_real, const char *dst_virt);
int cmd_copiar_vr(const char *disk_path, const char *src_virt, const char *dst_real);
int cmd_borrar(const char *disk_path, const char *virt_name);
int cmd_listar(const char *disk_path);

#endif
