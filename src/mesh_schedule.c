#include "mesh_schedule.h"

mesh_sched_result_t mesh_sched_next(const mesh_sched_input_t *input)
{
    mesh_sched_result_t result = {.chosen = MESH_SCHED_NONE, .background_age = 0};
    if (!input) return result;
    if (input->ack_ready && input->completed_acks < MESH_SCHED_ACK_BURST)
        result.chosen = MESH_SCHED_ACK;
    else if (input->control_ready)
        result.chosen = MESH_SCHED_CONTROL;
    else if (input->background_ready && input->background_age >= MESH_SCHED_BACKGROUND_AGE)
        result.chosen = MESH_SCHED_BACKGROUND;
    else if (input->chat_ready)
        result.chosen = MESH_SCHED_CHAT;
    else if (input->background_ready)
        result.chosen = MESH_SCHED_BACKGROUND;
    else if (input->ack_ready)   /* burst cap reached and nothing else queued */
        result.chosen = MESH_SCHED_ACK;
    if (input->background_ready && result.chosen != MESH_SCHED_BACKGROUND)
        result.background_age = input->background_age + 1;
    return result;
}
