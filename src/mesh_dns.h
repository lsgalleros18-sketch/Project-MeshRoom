#ifndef MESH_DNS_H
#define MESH_DNS_H
#include <stddef.h>
#include <stdint.h>

/* Returns the bounded DNS response length, or zero for a malformed query. */
size_t mesh_dns_response(const uint8_t *query, size_t query_length,
                         uint8_t *response, size_t response_capacity,
                         const uint8_t address[4]);

#endif
