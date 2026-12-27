#include <stdbool.h>
#include "timer.h"
#include "io.h"

#define PIC_MASTER 0x20
#define PIC_SLAVE  0xa0
#define PIC_EOI    0x20
#define PIT_RATE   1193182u

static volatile uint64_t ticks;

static void pic_write(uint16_t port, uint8_t value)
{
    outb(port, value);
    outb(0x80, 0);
}

void timer_init(void)
{
    pic_write(PIC_MASTER + 1, 0xff);
    pic_write(PIC_SLAVE + 1, 0xff);
    pic_write(PIC_MASTER, 0x11);
    pic_write(PIC_SLAVE, 0x11);
    pic_write(PIC_MASTER + 1, 32);
    pic_write(PIC_SLAVE + 1, 40);
    pic_write(PIC_MASTER + 1, 4);
    pic_write(PIC_SLAVE + 1, 2);
    pic_write(PIC_MASTER + 1, 1);
    pic_write(PIC_SLAVE + 1, 1);
    pic_write(PIC_MASTER + 1, 0xff);
    pic_write(PIC_SLAVE + 1, 0xff);

    uint16_t divisor = (PIT_RATE + TIMER_HZ / 2) / TIMER_HZ;
    outb(0x43, 0x34);
    outb(0x40, (uint8_t)divisor);
    outb(0x40, divisor >> 8);
    outb(PIC_MASTER + 1, 0xec);
}

uint64_t timer_ticks(void)
{
    return ticks;
}

#define CMOS_ADDR 0x70
#define CMOS_DATA 0x71
#define CMOS_SECOND 0x00
#define CMOS_MINUTE 0x02
#define CMOS_HOUR 0x04
#define CMOS_DAY 0x07
#define CMOS_MONTH 0x08
#define CMOS_YEAR 0x09
#define CMOS_STATUS_A 0x0a
#define CMOS_STATUS_B 0x0b
#define CMOS_CENTURY 0x32

struct rtc_time {
    uint8_t second, minute, hour, day, month, year, century;
};

static uint8_t cmos_read(uint8_t reg)
{
    outb(CMOS_ADDR, reg);
    return inb(CMOS_DATA);
}

static bool rtc_wait(void)
{
    for (unsigned i = 0; i < 1000000; i++) {
        if (!(cmos_read(CMOS_STATUS_A) & 0x80))
            return true;
    }
    return false;
}

static bool rtc_read(struct rtc_time *t)
{
    if (!rtc_wait())
        return false;
    t->second = cmos_read(CMOS_SECOND);
    t->minute = cmos_read(CMOS_MINUTE);
    t->hour = cmos_read(CMOS_HOUR);
    t->day = cmos_read(CMOS_DAY);
    t->month = cmos_read(CMOS_MONTH);
    t->year = cmos_read(CMOS_YEAR);
    t->century = cmos_read(CMOS_CENTURY);
    return !(cmos_read(CMOS_STATUS_A) & 0x80);
}

static unsigned bcd_to_binary(unsigned value)
{
    return (value & 0x0f) + (value >> 4) * 10;
}

static bool leap_year(unsigned year)
{
    return !(year % 4) && (year % 100 || !(year % 400));
}

static uint64_t days_since_epoch(unsigned year, unsigned month, unsigned day)
{
    year -= month <= 2;
    unsigned era = year / 400;
    unsigned year_of_era = year - era * 400;
    int shifted = (int)month + (month > 2 ? -3 : 9);
    unsigned day_of_year = (153 * (unsigned)shifted + 2) / 5 + day - 1;
    unsigned day_of_era = year_of_era * 365 + year_of_era / 4 -
                          year_of_era / 100 + day_of_year;
    return (uint64_t)era * 146097 + day_of_era - 719468;
}

uint64_t rtc_seconds(void)
{
    struct rtc_time first, second;
    bool valid = false;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        if (!rtc_read(&first))
            return 0;
        if (!rtc_read(&second))
            return 0;
        if (first.second == second.second && first.minute == second.minute &&
            first.hour == second.hour && first.day == second.day &&
            first.month == second.month && first.year == second.year &&
            first.century == second.century) {
            valid = true;
            break;
        }
    }
    if (!valid)
        return 0;

    uint8_t status = cmos_read(CMOS_STATUS_B);
    bool binary = status & 0x04;
    unsigned sec = second.second, min = second.minute;
    unsigned hour = second.hour & 0x7f;
    unsigned day = second.day, month = second.month;
    unsigned year = second.year, century = second.century;
    if (!binary) {
        sec = bcd_to_binary(sec);
        min = bcd_to_binary(min);
        hour = bcd_to_binary(hour);
        day = bcd_to_binary(day);
        month = bcd_to_binary(month);
        year = bcd_to_binary(year);
        century = bcd_to_binary(century);
    }
    if (!(status & 0x02)) {
        hour %= 12;
        if (second.hour & 0x80)
            hour += 12;
    }
    if (!century)
        century = 20;
    year += century * 100;

    static const uint8_t month_days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (year < 1970 || year > 9999 || month < 1 || month > 12 ||
        day < 1 || day > month_days[month - 1] + (unsigned)(month == 2 && leap_year(year)) ||
        hour > 23 || min > 59 || sec > 59)
        return 0;

    uint64_t days = days_since_epoch(year, month, day);
    return days * 86400 + hour * 3600 + min * 60 + sec;
}

void irq_handler(uint64_t irq)
{
    if (irq == 7 || irq == 15) {
        uint16_t port = irq == 7 ? PIC_MASTER : PIC_SLAVE;
        outb(port, 0x0b);
        if (!(inb(port) & 0x80)) {
            if (irq == 15)
                outb(PIC_MASTER, PIC_EOI);
            return;
        }
    }
    if (irq == 0)
        ticks++;
    if (irq >= 8)
        outb(PIC_SLAVE, PIC_EOI);
    outb(PIC_MASTER, PIC_EOI);
}
