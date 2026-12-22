#include "mesh_rtc.h"

#include <assert.h>
#include <stddef.h>

int main(void)
{
    /* 2026-12-04 07:25:06 UTC -> 0x6A6B1B12. */
    uint8_t regs[7] = {0x06, 0x25, 0x07, 0x05, 0x04, 0x12, 0x26};
    uint32_t epoch = 0;
    assert(mesh_rtc_epoch_from_regs(regs, &epoch));
    assert(epoch == 1796369106u);

    /* Leap day 2024-02-29 is valid; 2023-02-29 is not. */
    uint8_t leap[7] = {0x00, 0x00, 0x00, 0x04, 0x29, 0x02, 0x24};
    assert(mesh_rtc_epoch_from_regs(leap, &epoch) && epoch == 1709164800u);
    leap[6] = 0x23;
    assert(!mesh_rtc_epoch_from_regs(leap, &epoch));

    /* BCD and range checks: an impossible time is refused, not wrapped. */
    uint8_t bad[7] = {0x60, 0x00, 0x00, 0x01, 0x01, 0x01, 0x24};
    assert(!mesh_rtc_epoch_from_regs(bad, &epoch));
    bad[0] = 0x00; bad[2] = 0x24;
    assert(!mesh_rtc_epoch_from_regs(bad, &epoch));
    bad[2] = 0x00; bad[5] = 0x13;
    assert(!mesh_rtc_epoch_from_regs(bad, &epoch));
    bad[5] = 0x01; bad[4] = 0x00;
    assert(!mesh_rtc_epoch_from_regs(bad, &epoch));
    assert(!mesh_rtc_epoch_from_regs(NULL, &epoch));
    assert(!mesh_rtc_epoch_from_regs(regs, NULL));

    /* 12-hour mode is converted, and the weekday register is ignored. */
    uint8_t twelve[7] = {0x00, 0x00, 0x51, 0x00, 0x01, 0x01, 0x26};
    assert(mesh_rtc_epoch_from_regs(twelve, &epoch) && epoch == 1767265200u);
    twelve[2] = 0x71;   /* 11 PM */
    assert(mesh_rtc_epoch_from_regs(twelve, &epoch) && epoch == 1767308400u);
    twelve[2] = 0x52;   /* 12 AM is midnight */
    assert(mesh_rtc_epoch_from_regs(twelve, &epoch) && epoch == 1767225600u);
    assert(mesh_rtc_bcd(0x59) == 59 && mesh_rtc_bcd(0x12) == 12);

    /* A saved reading advances by whole uptime seconds. */
    assert(mesh_rtc_advance(1796369106u, 1000000ULL, 1000000ULL) == 1796369106u);
    assert(mesh_rtc_advance(1796369106u, 1000000ULL, 5500000ULL) == 1796369110u);
    assert(mesh_rtc_advance(1796369106u, 1000000ULL, 3601000000ULL) == 1796372706u);
    return 0;
}
