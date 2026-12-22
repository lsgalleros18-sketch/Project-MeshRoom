#ifndef MESH_MEMORY_H
#define MESH_MEMORY_H

#include <stddef.h>

void mesh_memory_init(void);
void mesh_memory_log(void);
int mesh_memory_json(char *out, size_t capacity);

#endif
