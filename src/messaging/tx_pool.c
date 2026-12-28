#include "messaging/tx_pool.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

_Static_assert(TX_POOL_SLOTS <= 255, "a handle is one byte");
_Static_assert(TX_POOL_SLOTS < 256, "handles must not wrap");

static tx_frame_t s_frames[TX_POOL_SLOTS];
/* Free slot indices; the queue is the lock, so allocation needs no mutex. */
static QueueHandle_t s_free_slots;

void tx_pool_init(void)
{
    if (s_free_slots) return;
    s_free_slots = xQueueCreate(TX_POOL_SLOTS, sizeof(tx_handle_t));
    if (!s_free_slots) return;
    for (unsigned i = 0; i < TX_POOL_SLOTS; ++i) {
        tx_handle_t handle = (tx_handle_t)i;
        (void)xQueueSend(s_free_slots, &handle, 0);
    }
}

tx_frame_t *tx_pool_alloc(tx_handle_t *handle)
{
    if (!s_free_slots || !handle ||
        xQueueReceive(s_free_slots, handle, 0) != pdTRUE) return NULL;
    /* Clear the slot so a stale relay flag cannot cancel a new frame. */
    memset(&s_frames[*handle], 0, sizeof s_frames[*handle]);
    return &s_frames[*handle];
}

tx_frame_t *tx_pool_get(tx_handle_t handle)
{
    return handle < TX_POOL_SLOTS ? &s_frames[handle] : NULL;
}

void tx_pool_free(tx_handle_t handle)
{
    if (!s_free_slots || handle >= TX_POOL_SLOTS) return;
    (void)xQueueSend(s_free_slots, &handle, 0);
}
