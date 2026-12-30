/* Optional DS3231 wall clock on I2C (SDA GPIO8, SCL GPIO9, address 0x68).
 * The conversion is pure so it is host-tested; an absent or unreadable part
 * returns false and the phone-provided /api/time offset stays in use. */
#ifndef MESH_RTC_H
#define MESH_RTC_H

#include <stdbool.h>
#include <stdint.h>

/* DS3231 regs 0..6: second, minute, hour, weekday, day, month, year, all BCD.
 * The two-digit year is read as 20xx. */
static inline unsigned mesh_rtc_bcd(unsigned value)
{
    return (value >> 4) * 10u + (value & 0x0Fu);
}

static inline bool mesh_rtc_leap(unsigned year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static inline unsigned mesh_rtc_month_days(unsigned year, unsigned month)
{
    static const uint8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    return month == 2 && mesh_rtc_leap(year) ? 29 : days[month - 1];
}

static inline unsigned mesh_rtc_to_bcd(unsigned value)
{
    return ((value / 10u) << 4) | (value % 10u);
}

static inline bool mesh_rtc_epoch_from_regs(const uint8_t regs[7], uint32_t *epoch)
{
    if (!regs || !epoch) return false;
    unsigned second = mesh_rtc_bcd(regs[0] & 0x7F);
    unsigned minute = mesh_rtc_bcd(regs[1]);
    /* Bit 6 selects 12-hour mode; bit 5 is PM. Only then does the hour wrap. */
    unsigned hour = mesh_rtc_bcd(regs[2] & (regs[2] & 0x40 ? 0x1F : 0x3F));
    if (regs[2] & 0x40) hour = (hour % 12u) + ((regs[2] & 0x20) ? 12u : 0u);
    unsigned day = mesh_rtc_bcd(regs[4] & 0x3F);
    unsigned month = mesh_rtc_bcd(regs[5] & 0x1F);
    unsigned year = 2000u + mesh_rtc_bcd(regs[6]);
    if (second > 59 || minute > 59 || hour > 23 || year > 2099 ||
        !day || day > mesh_rtc_month_days(year, month)) return false;
    uint32_t days = 0;
    for (unsigned y = 1970; y < year; ++y) days += mesh_rtc_leap(y) ? 366u : 365u;
    for (unsigned m = 1; m < month; ++m) days += mesh_rtc_month_days(year, m);
    days += day - 1;
    *epoch = days * 86400u + hour * 3600u + minute * 60u + second;
    return true;
}

/* Converts a UTC epoch (2000-01-01 to 2099-12-31) to DS3231 regs 0..6 in
 * 24-hour BCD, with the century bit clear and a weekday in 1..7. */
static inline bool mesh_rtc_regs_from_epoch(uint32_t epoch, uint8_t regs[7])
{
    if (!regs || epoch < 946684800u || epoch >= 4102444800u) return false;
    uint32_t days = epoch / 86400u;
    unsigned secday = epoch % 86400u;
    unsigned hour = secday / 3600u;
    unsigned minute = (secday % 3600u) / 60u;
    unsigned second = secday % 60u;
    unsigned year = 1970;
    for (;;) {
        unsigned ydays = mesh_rtc_leap(year) ? 366u : 365u;
        if (days < ydays) break;
        days -= ydays;
        ++year;
    }
    unsigned month = 1;
    while (month < 12) {
        unsigned mdays = mesh_rtc_month_days(year, month);
        if (days < mdays) break;
        days -= mdays;
        ++month;
    }
    unsigned day = days + 1u;
    regs[0] = (uint8_t)mesh_rtc_to_bcd(second);
    regs[1] = (uint8_t)mesh_rtc_to_bcd(minute);
    regs[2] = (uint8_t)mesh_rtc_to_bcd(hour);     /* bit 6 clear: 24-hour mode */
    regs[3] = (uint8_t)(((epoch / 86400u) + 4u) % 7u + 1u);
    regs[4] = (uint8_t)mesh_rtc_to_bcd(day);
    regs[5] = (uint8_t)mesh_rtc_to_bcd(month);    /* bit 7 clear: century bit */
    regs[6] = (uint8_t)mesh_rtc_to_bcd(year % 100u);
    return true;
}

/* Wall-clock epoch: a saved reading advanced by elapsed uptime. */
static inline uint32_t mesh_rtc_advance(uint32_t epoch, uint64_t base_us, uint64_t now_us)
{
    return epoch + (uint32_t)((now_us - base_us) / 1000000u);
}

/* Reads the clock once; false when the part is absent, the oscillator stopped
 * (OSF set), or the date is invalid. */
bool mesh_rtc_read(uint32_t *epoch);
/* True when a DS3231 answers on the I2C bus. */
bool mesh_rtc_present(void);
/* Writes regs 0..6 in one burst and clears OSF; false when the part is absent
 * or a transfer fails. */
bool mesh_rtc_write(uint32_t epoch);

#endif
