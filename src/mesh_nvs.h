#ifndef MESH_NVS_H
#define MESH_NVS_H

#include "esp_err.h"

#define MESH_NVS_CONFIG   "meshcfg"
#define MESH_NVS_SECURITY "meshsec"
#define MESH_NVS_AUTH     "meshauth"
#define MESH_NVS_QUEUES   "meshqueue"

/* Move values from the original shared namespace before normal startup. */
esp_err_t mesh_nvs_migrate(void);

#endif
