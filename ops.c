#include "vfs.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t calc_index_blocks(uint32_t data_blocks) {
    if (data_blocks <= NUM_DIRECT) return 0;

    uint32_t rem = data_blocks - NUM_DIRECT;
    if (rem <= PTRS_PER_BLOCK) {
        return 1; /* Solo indirecto simple */
    }

    rem -= PTRS_PER_BLOCK;
    uint32_t l2_blocks = (rem + PTRS_PER_BLOCK - 1) / PTRS_PER_BLOCK;
    
    return 1 + 1 + l2_blocks;
}

static void init_empty_inode(Inodo *inodo) {
    memset(inodo, 0, sizeof(Inodo));
    for (int i = 0; i < NUM_DIRECT; i++) inodo->directos[i] = INVALID_BLOCK;
    inodo->indirecto_simple = INVALID_BLOCK;
    inodo->indirecto_doble = INVALID_BLOCK;
}

static bool set_logical_data_block(FILE *fp, Superbloque *sb, Inodo *inodo, uint32_t logical_idx, uint32_t data_blk) {
    if (logical_idx < NUM_DIRECT) {
        inodo->directos[logical_idx] = data_blk;
        return true;
    }

    logical_idx -= NUM_DIRECT;
    uint32_t ptr_buf[PTRS_PER_BLOCK];

    if (logical_idx < PTRS_PER_BLOCK) {
        if (inodo->indirecto_simple == INVALID_BLOCK) {
            uint32_t idx_blk = alloc_data_block(fp, sb);
            if (idx_blk == INVALID_BLOCK) return false;
            inodo->indirecto_simple = idx_blk;
            for (int i = 0; i < PTRS_PER_BLOCK; i++) ptr_buf[i] = INVALID_BLOCK;
        } else {
            if (!read_block(fp, inodo->indirecto_simple, ptr_buf)) return false;
        }
        ptr_buf[logical_idx] = data_blk;
        return write_block(fp, inodo->indirecto_simple, ptr_buf);
    }

    logical_idx -= PTRS_PER_BLOCK;
    uint32_t l1_idx = logical_idx / PTRS_PER_BLOCK;
    uint32_t l2_idx = logical_idx % PTRS_PER_BLOCK;

    uint32_t l1_buf[PTRS_PER_BLOCK];
    if (inodo->indirecto_doble == INVALID_BLOCK) {
        uint32_t l1_blk = alloc_data_block(fp, sb);
        if (l1_blk == INVALID_BLOCK) return false;
        inodo->indirecto_doble = l1_blk;
        for (int i = 0; i < PTRS_PER_BLOCK; i++) l1_buf[i] = INVALID_BLOCK;
    } else {
        if (!read_block(fp, inodo->indirecto_doble, l1_buf)) return false;
    }

    uint32_t l2_buf[PTRS_PER_BLOCK];
    if (l1_buf[l1_idx] == INVALID_BLOCK) {
        uint32_t l2_blk = alloc_data_block(fp, sb);
        if (l2_blk == INVALID_BLOCK) return false;
        l1_buf[l1_idx] = l2_blk;
        if (!write_block(fp, inodo->indirecto_doble, l1_buf)) return false;
        for (int i = 0; i < PTRS_PER_BLOCK; i++) l2_buf[i] = INVALID_BLOCK;
    } else {
        if (!read_block(fp, l1_buf[l1_idx], l2_buf)) return false;
    }

    l2_buf[l2_idx] = data_blk;
    return write_block(fp, l1_buf[l1_idx], l2_buf);
}

static uint32_t get_logical_data_block(FILE *fp, const Inodo *inodo, uint32_t logical_idx) {
    if (logical_idx < NUM_DIRECT) {
        return inodo->directos[logical_idx];
    }

    logical_idx -= NUM_DIRECT;
    uint32_t ptr_buf[PTRS_PER_BLOCK];

    if (logical_idx < PTRS_PER_BLOCK) {
        if (inodo->indirecto_simple == INVALID_BLOCK) return INVALID_BLOCK;
        if (!read_block(fp, inodo->indirecto_simple, ptr_buf)) return INVALID_BLOCK;
        return ptr_buf[logical_idx];
    }

    logical_idx -= PTRS_PER_BLOCK;
    uint32_t l1_idx = logical_idx / PTRS_PER_BLOCK;
    uint32_t l2_idx = logical_idx % PTRS_PER_BLOCK;

    if (inodo->indirecto_doble == INVALID_BLOCK) return INVALID_BLOCK;
    if (!read_block(fp, inodo->indirecto_doble, ptr_buf)) return INVALID_BLOCK;
    uint32_t l2_blk = ptr_buf[l1_idx];
    if (l2_blk == INVALID_BLOCK) return INVALID_BLOCK;

    if (!read_block(fp, l2_blk, ptr_buf)) return INVALID_BLOCK;
    return ptr_buf[l2_idx];
}

static int find_file_in_dir(FILE *fp, const Superbloque *sb, const char *name, EntradaDir *out_entry) {
    EntradaDir entry;
    for (uint32_t i = 0; i < sb->total_inodes; i++) {
        if (!read_dir_entry(fp, sb, i, &entry)) return -1;
        if (entry.nombre[0] != '\0' && strncmp(entry.nombre, name, MAX_FILENAME) == 0) {
            if (out_entry) *out_entry = entry;
            return (int)i;
        }
    }
    return -1;
}

int cmd_formatear(const char *disk_path, uint32_t size_mb, bool force) {
    if (size_mb == 0) {
        fprintf(stderr, "Error: El tamaño debe ser mayor a 0 MB.\n");
        return 1;
    }

    if (access(disk_path, F_OK) == 0 && !force) {
        printf("El archivo '%s' ya existe. ¿Desea sobrescribirlo? (s/n): ", disk_path);
        int resp = getchar();
        if (resp != 's' && resp != 'S') {
            printf("Operación cancelada.\n");
            return 0;
        }
    }

    uint32_t total_blocks = (size_mb * 1024U * 1024U) / BLOCK_SIZE;
    uint32_t total_inodes = MAX_INODES;
    uint32_t inode_table_blocks = (total_inodes * sizeof(Inodo) + BLOCK_SIZE - 1) / BLOCK_SIZE;
    uint32_t root_dir_blocks = (total_inodes * sizeof(EntradaDir) + BLOCK_SIZE - 1) / BLOCK_SIZE; 

    uint32_t data_bitmap_blocks = (total_blocks + (BLOCK_SIZE * 8) - 1) / (BLOCK_SIZE * 8);
    uint32_t control_blocks = 1 + 1 + data_bitmap_blocks + inode_table_blocks + root_dir_blocks;

    if (total_blocks <= control_blocks + 16) {
        fprintf(stderr, "Error: Tamaño insuficiente para alojar metadatos y área mínima de datos.\n");
        return 1;
    }

    FILE *fp = fopen(disk_path, "wb+");
    if (!fp) {
        perror("Error al crear el disco virtual");
        return 1;
    }

    uint8_t zero_block[BLOCK_SIZE] = {0};
    for (uint32_t i = 0; i < total_blocks; i++) {
        if (!write_block(fp, i, zero_block)) {
            fprintf(stderr, "Error de escritura inicializando el bloque %u.\n", i);
            fclose(fp);
            return 1;
        }
    }

    Superbloque sb;
    memset(&sb, 0, sizeof(Superbloque));
    memcpy(sb.magic, MAGIC_STR, strlen(MAGIC_STR));
    sb.block_size = BLOCK_SIZE;
    sb.total_blocks = total_blocks;
    sb.total_inodes = total_inodes;
    sb.inode_bitmap_start = 1;
    sb.data_bitmap_start = 2;
    sb.inode_table_start = sb.data_bitmap_start + data_bitmap_blocks;
    sb.root_dir_start = sb.inode_table_start + inode_table_blocks;
    sb.data_area_start = sb.root_dir_start + root_dir_blocks;
    sb.data_blocks_count = total_blocks - sb.data_area_start;
    sb.free_blocks = sb.data_blocks_count;
    sb.free_inodes = total_inodes;

    if (!write_superblock(fp, &sb)) {
        fprintf(stderr, "Error al escribir el Superbloque.\n");
        fclose(fp);
        return 1;
    }

    Inodo empty_inodo;
    init_empty_inode(&empty_inodo);
    for (uint32_t i = 0; i < total_inodes; i++) {
        write_inode(fp, &sb, i, &empty_inodo);
    }

    EntradaDir empty_dir;
    memset(&empty_dir, 0, sizeof(EntradaDir));
    empty_dir.num_inodo = INVALID_INODE;
    for (uint32_t i = 0; i < total_inodes; i++) {
        write_dir_entry(fp, &sb, i, &empty_dir);
    }

    fclose(fp);
    printf("Disco '%s' formateado correctamente (%u MB | %u bloques totales | %u bloques de datos).\n",
           disk_path, size_mb, sb.total_blocks, sb.data_blocks_count);
    return 0;
}

int cmd_copiar_rv(const char *disk_path, const char *src_real, const char *dst_virt) {
    if (strlen(dst_virt) == 0 || strlen(dst_virt) >= MAX_FILENAME) {
        fprintf(stderr, "Error: El nombre destino debe tener entre 1 y %d caracteres.\n", MAX_FILENAME - 1);
        return 1;
    }

    FILE *src = fopen(src_real, "rb");
    if (!src) {
        perror("Error al abrir archivo origen real");
        return 1;
    }

    fseek(src, 0, SEEK_END);
    long file_size = ftell(src);
    fseek(src, 0, SEEK_SET);

    if (file_size < 0 || (uint64_t)file_size > MAX_FILE_BYTES) {
        fprintf(stderr, "Error: El archivo excede la capacidad máxima de un nodo-i (%.2f MB).\n",
                (double)MAX_FILE_BYTES / (1024.0 * 1024.0));
        fclose(src);
        return 1;
    }

    FILE *disk = fopen(disk_path, "rb+");
    if (!disk) {
        perror("Error al abrir disco virtual");
        fclose(src);
        return 1;
    }

    Superbloque sb;
    if (!read_superblock(disk, &sb)) {
        fprintf(stderr, "Error: Archivo de disco virtual inválido o corrupto.\n");
        fclose(src);
        fclose(disk);
        return 1;
    }

    if (find_file_in_dir(disk, &sb, dst_virt, NULL) != -1) {
        fprintf(stderr, "Error: Ya existe un archivo llamado '%s' en el disco virtual.\n", dst_virt);
        fclose(src);
        fclose(disk);
        return 1;
    }

    if (sb.free_inodes == 0) {
        fprintf(stderr, "Error: No hay nodos-i libres disponibles.\n");
        fclose(src);
        fclose(disk);
        return 1;
    }

    uint32_t data_blocks_needed = (file_size == 0) ? 0 : (uint32_t)((file_size + BLOCK_SIZE - 1) / BLOCK_SIZE);
    uint32_t index_blocks_needed = calc_index_blocks(data_blocks_needed);
    uint32_t total_blocks_needed = data_blocks_needed + index_blocks_needed;

    if (sb.free_blocks < total_blocks_needed) {
        fprintf(stderr, "Error: Espacio insuficiente (requiere %u bloques: %u datos + %u índices; libres: %u).\n",
                total_blocks_needed, data_blocks_needed, index_blocks_needed, sb.free_blocks);
        fclose(src);
        fclose(disk);
        return 1;
    }

    int inode_idx = alloc_inode(disk, &sb);
    if (inode_idx < 0) {
        fprintf(stderr, "Error interno al asignar nodo-i.\n");
        fclose(src);
        fclose(disk);
        return 1;
    }

    Inodo inodo;
    init_empty_inode(&inodo);
    inodo.ocupado = 1;
    inodo.tam_bytes = (uint32_t)file_size;
    inodo.bloques_datos = data_blocks_needed;
    inodo.fecha_creacion = (int64_t)time(NULL);

    uint8_t buffer[BLOCK_SIZE];
    for (uint32_t b = 0; b < data_blocks_needed; b++) {
        memset(buffer, 0, BLOCK_SIZE);
        size_t n = fread(buffer, 1, BLOCK_SIZE, src);
        if (n == 0 && ferror(src)) {
            fprintf(stderr, "Error leyendo archivo origen.\n");
            fclose(src);
            fclose(disk);
            return 1;
        }

        uint32_t phys_blk = alloc_data_block(disk, &sb);
        if (phys_blk == INVALID_BLOCK || !write_block(disk, phys_blk, buffer) ||
            !set_logical_data_block(disk, &sb, &inodo, b, phys_blk)) {
            fprintf(stderr, "Error asignando bloque %u en disco virtual.\n", b);
            fclose(src);
            fclose(disk);
            return 1;
        }
    }

    write_inode(disk, &sb, (uint32_t)inode_idx, &inodo);

    EntradaDir entry;
    for (uint32_t i = 0; i < sb.total_inodes; i++) {
        read_dir_entry(disk, &sb, i, &entry);
        if (entry.nombre[0] == '\0') {
            memset(&entry, 0, sizeof(EntradaDir));
            strncpy(entry.nombre, dst_virt, MAX_FILENAME - 1);
            entry.num_inodo = (uint32_t)inode_idx;
            write_dir_entry(disk, &sb, i, &entry);
            break;
        }
    }

    write_superblock(disk, &sb);
    fclose(src);
    fclose(disk);

    printf("Copiado '%s' -> '%s' (%u bytes | %u bloques datos | %u bloques índices).\n",
           src_real, dst_virt, inodo.tam_bytes, data_blocks_needed, index_blocks_needed);
    return 0;
}

int cmd_copiar_vr(const char *disk_path, const char *src_virt, const char *dst_real) {
    FILE *disk = fopen(disk_path, "rb");
    if (!disk) {
        perror("Error al abrir disco virtual");
        return 1;
    }

    Superbloque sb;
    if (!read_superblock(disk, &sb)) {
        fprintf(stderr, "Error: Archivo de disco virtual inválido.\n");
        fclose(disk);
        return 1;
    }

    EntradaDir entry;
    if (find_file_in_dir(disk, &sb, src_virt, &entry) == -1) {
        fprintf(stderr, "Error: El archivo '%s' no existe en el disco virtual.\n", src_virt);
        fclose(disk);
        return 1;
    }

    Inodo inodo;
    if (!read_inode(disk, &sb, entry.num_inodo, &inodo) || !inodo.ocupado) {
        fprintf(stderr, "Error: Nodo-i corrupto o libre.\n");
        fclose(disk);
        return 1;
    }

    FILE *dst = fopen(dst_real, "wb");
    if (!dst) {
        perror("Error al crear archivo destino real");
        fclose(disk);
        return 1;
    }

    uint32_t bytes_left = inodo.tam_bytes;
    uint8_t buffer[BLOCK_SIZE];

    for (uint32_t b = 0; b < inodo.bloques_datos && bytes_left > 0; b++) {
        uint32_t phys_blk = get_logical_data_block(disk, &inodo, b);
        if (phys_blk == INVALID_BLOCK || !read_block(disk, phys_blk, buffer)) {
            fprintf(stderr, "Error leyendo bloque lógico %u del archivo.\n", b);
            fclose(dst);
            fclose(disk);
            return 1;
        }
        uint32_t to_write = (bytes_left < BLOCK_SIZE) ? bytes_left : BLOCK_SIZE;
        fwrite(buffer, 1, to_write, dst);
        bytes_left -= to_write;
    }

    fclose(dst);
    fclose(disk);
    printf("Extraído '%s' -> '%s' (%u bytes).\n", src_virt, dst_real, inodo.tam_bytes);
    return 0;
}

int cmd_borrar(const char *disk_path, const char *virt_name) {
    FILE *disk = fopen(disk_path, "rb+");
    if (!disk) {
        perror("Error al abrir disco virtual");
        return 1;
    }

    Superbloque sb;
    if (!read_superblock(disk, &sb)) {
        fprintf(stderr, "Error: Disco virtual inválido.\n");
        fclose(disk);
        return 1;
    }

    EntradaDir entry;
    int dir_idx = find_file_in_dir(disk, &sb, virt_name, &entry);
    if (dir_idx == -1) {
        fprintf(stderr, "Error: El archivo '%s' no existe.\n", virt_name);
        fclose(disk);
        return 1;
    }

    Inodo inodo;
    if (!read_inode(disk, &sb, entry.num_inodo, &inodo)) {
        fprintf(stderr, "Error leyendo nodo-i.\n");
        fclose(disk);
        return 1;
    }

    for (int i = 0; i < NUM_DIRECT; i++) {
        if (inodo.directos[i] != INVALID_BLOCK) {
            free_data_block(disk, &sb, inodo.directos[i]);
        }
    }

    if (inodo.indirecto_simple != INVALID_BLOCK) {
        uint32_t ptrs[PTRS_PER_BLOCK];
        if (read_block(disk, inodo.indirecto_simple, ptrs)) {
            for (int i = 0; i < PTRS_PER_BLOCK; i++) {
                if (ptrs[i] != INVALID_BLOCK) {
                    free_data_block(disk, &sb, ptrs[i]);
                }
            }
        }
        free_data_block(disk, &sb, inodo.indirecto_simple);
    }

    if (inodo.indirecto_doble != INVALID_BLOCK) {
        uint32_t l1_ptrs[PTRS_PER_BLOCK];
        if (read_block(disk, inodo.indirecto_doble, l1_ptrs)) {
            for (int i = 0; i < PTRS_PER_BLOCK; i++) {
                if (l1_ptrs[i] != INVALID_BLOCK) {
                    uint32_t l2_ptrs[PTRS_PER_BLOCK];
                    if (read_block(disk, l1_ptrs[i], l2_ptrs)) {
                        for (int j = 0; j < PTRS_PER_BLOCK; j++) {
                            if (l2_ptrs[j] != INVALID_BLOCK) {
                                free_data_block(disk, &sb, l2_ptrs[j]);
                            }
                        }
                    }
                    free_data_block(disk, &sb, l1_ptrs[i]);
                }
            }
        }
        free_data_block(disk, &sb, inodo.indirecto_doble);
    }

    free_inode(disk, &sb, entry.num_inodo);
    init_empty_inode(&inodo);
    write_inode(disk, &sb, entry.num_inodo, &inodo);

    memset(&entry, 0, sizeof(EntradaDir));
    entry.num_inodo = INVALID_INODE;
    write_dir_entry(disk, &sb, (uint32_t)dir_idx, &entry);

    write_superblock(disk, &sb);
    fclose(disk);
    printf("Archivo '%s' eliminado y todos sus recursos liberados.\n", virt_name);
    return 0;
}

int cmd_listar(const char *disk_path) {
    FILE *disk = fopen(disk_path, "rb");
    if (!disk) {
        perror("Error al abrir disco virtual");
        return 1;
    }

    Superbloque sb;
    if (!read_superblock(disk, &sb)) {
        fprintf(stderr, "Error: Disco virtual inválido.\n");
        fclose(disk);
        return 1;
    }

    printf("%-28s | %-6s | %-12s | %-13s | %-15s | %-20s\n",
           "Nombre", "Nodo-i", "Tamano (B)", "Bloques Datos", "Bloques Indices", "Fecha Creacion");
    printf("------------------------------------------------------------------------------------------------------------\n");

    EntradaDir entry;
    Inodo inodo;
    char time_buf[24];

    for (uint32_t i = 0; i < sb.total_inodes; i++) {
        if (!read_dir_entry(disk, &sb, i, &entry)) continue;
        if (entry.nombre[0] != '\0') {
            if (read_inode(disk, &sb, entry.num_inodo, &inodo) && inodo.ocupado) {
                time_t t = (time_t)inodo.fecha_creacion;
                struct tm *tm_info = localtime(&t);
                strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm_info);

                uint32_t idx_blocks = calc_index_blocks(inodo.bloques_datos);
                printf("%-28s | %-6u | %-12u | %-13u | %-15u | %-20s\n",
                       entry.nombre, entry.num_inodo, inodo.tam_bytes,
                       inodo.bloques_datos, idx_blocks, time_buf);
            }
        }
    }

    uint64_t free_bytes = (uint64_t)sb.free_blocks * BLOCK_SIZE;
    printf("------------------------------------------------------------------------------------------------------------\n");
    printf("Resumen: Nodos-i libres: %u/%u | Bloques datos libres: %u/%u | Espacio disponible: %llu bytes (%.2f KB)\n",
           sb.free_inodes, sb.total_inodes,
           sb.free_blocks, sb.data_blocks_count,
           (unsigned long long)free_bytes, (double)free_bytes / 1024.0);

    fclose(disk);
    return 0;
}
