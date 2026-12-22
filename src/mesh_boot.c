#include "mesh_boot.h"

mesh_boot_action_t mesh_boot_plan(mesh_boot_inputs_t in)
{
    if (!in.resources || !in.web) return MESH_BOOT_ABORT;
    return in.state == MESH_BOOT_CONFIGURED ? MESH_BOOT_RUN : MESH_BOOT_SETUP_ONLY;
}
