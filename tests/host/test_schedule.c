#include "mesh_schedule.h"

#include <assert.h>
#include <stdio.h>

static mesh_sched_input_t all_ready(unsigned completed_acks, unsigned background_age)
{
    mesh_sched_input_t in = {
        .ack_ready = true, .control_ready = true, .chat_ready = true,
        .background_ready = true, .completed_acks = completed_acks,
        .background_age = background_age,
    };
    return in;
}

int main(void)
{
    /* ACKs first, and a run of them is capped so chat still moves. */
    mesh_sched_input_t in = all_ready(0, 0);
    mesh_sched_result_t r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_ACK);
    assert(r.background_age == 1);

    in = all_ready(MESH_SCHED_ACK_BURST, 0);
    r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_CONTROL);

    /* Essential control before chat, chat before background. */
    in = all_ready(MESH_SCHED_ACK_BURST, 0);
    in.control_ready = false;
    assert(mesh_sched_next(&in).chosen == MESH_SCHED_CHAT);

    in = all_ready(MESH_SCHED_ACK_BURST, 0);
    in.control_ready = false;
    in.chat_ready = false;
    r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_BACKGROUND && r.background_age == 0);

    /* With nothing else waiting an ACK still sends after its burst cap. */
    in = all_ready(MESH_SCHED_ACK_BURST, 0);
    in.control_ready = in.chat_ready = in.background_ready = false;
    r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_ACK);

    /* A ready background frame is rescued after the aging threshold, ahead of
     * chat, but never ahead of an ACK. */
    in = all_ready(MESH_SCHED_ACK_BURST, MESH_SCHED_BACKGROUND_AGE);
    r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_CONTROL);
    assert(r.background_age == MESH_SCHED_BACKGROUND_AGE + 1);

    in = all_ready(MESH_SCHED_ACK_BURST, MESH_SCHED_BACKGROUND_AGE);
    in.control_ready = false;
    r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_BACKGROUND && r.background_age == 0);

    in = all_ready(0, 100);
    assert(mesh_sched_next(&in).chosen == MESH_SCHED_ACK);

    /* Under a permanently full chat queue, background still runs regularly. */
    unsigned age = 0, runs = 0;
    for (unsigned pass = 0; pass < 30; ++pass) {
        mesh_sched_input_t chatty = {
            .chat_ready = true, .background_ready = true, .background_age = age,
        };
        mesh_sched_result_t out = mesh_sched_next(&chatty);
        age = out.background_age;
        if (out.chosen == MESH_SCHED_BACKGROUND) ++runs;
        else assert(out.chosen == MESH_SCHED_CHAT);
    }
    assert(runs == 30 / (MESH_SCHED_BACKGROUND_AGE + 1));

    /* Nothing ready costs nothing and resets the age. */
    in = all_ready(MESH_SCHED_ACK_BURST, 0);
    in.ack_ready = in.control_ready = in.chat_ready = in.background_ready = false;
    in.background_age = 5;
    r = mesh_sched_next(&in);
    assert(r.chosen == MESH_SCHED_NONE && r.background_age == 0);

    puts("schedule: all checks passed");
    return 0;
}
