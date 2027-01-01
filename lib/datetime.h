/* datetime.h — calendar dates, times of day and wall-clock timestamps, with
 * RFC 3339 parsing and formatting. A port of Blood's std.time.
 *
 * (Not called time.h: on the include path that would hide the C library's
 * <time.h> from every other file.)
 *
 * Single-header, same pattern as base.h. Needs base.h. In exactly ONE
 * translation unit:
 *
 *     #define BASE_IMPLEMENTATION
 *     #define DATETIME_IMPLEMENTATION
 *     #include "datetime.h"
 *
 * Usage:
 *
 *     timestamp now = timestamp_now();
 *     string s = timestamp_rfc3339(&a, now);      // 2026-11-06T22:05:00.125Z
 *
 *     timestamp t;
 *     if (timestamp_parse_rfc3339(s, &t, NULL)) {
 *        datetime dt;
 *        if (datetime_local(t, &dt))
 *           s = datetime_format(&a, dt, S("%a %e %b %Y, %H:%M"));
 *     }
 *
 *     date d;
 *     if (date_make(2026, 1, 31, &d) && date_add_months(d, 1, &d))
 *        s = date_string(&a, d);                  // 2026-02-28
 *
 * The calendar is the proleptic Gregorian one, for every i32 year (year 0 is
 * 1 BC). There are no leap seconds, as in Unix time. Names are English
 * whatever the C locale is.
 *
 * A `date`, `time_of_day` or `datetime` from this library is always valid. If
 * you fill one in by hand, check it with date_valid first: functions taking
 * one assume its fields are in range.
 *
 * Functions that can fail return false and leave *out untouched.
 */

// >>header
#ifndef DATETIME_H
#define DATETIME_H

#ifndef BASE_H
#include "base.h"
#endif

// ---------------------------------------------------------------------------
// Dates
// ---------------------------------------------------------------------------

typedef struct {
   i32 year;
   u8 month; // 1..12
   u8 day;   // 1..31
} date;

typedef enum {
   WEEKDAY_MON,
   WEEKDAY_TUE,
   WEEKDAY_WED,
   WEEKDAY_THU,
   WEEKDAY_FRI,
   WEEKDAY_SAT,
   WEEKDAY_SUN,
} weekday;

// Day numbers of the first day of year INT32_MIN and the last of INT32_MAX.
#define DATE_MIN_DAY (-784353015833LL)
#define DATE_MAX_DAY 784351576776LL

bool date_is_leap(i32 year);
int date_days_in_month(i32 year, int month); // 0 if month isn't 1..12

bool date_make(i32 year, int month, int day, date *out); // false: no such day
bool date_valid(date d);
int date_cmp(date a, date b); // <0, 0, >0

// Days since 1970-01-01, negative before it.
i64 date_to_days(date d);
bool date_from_days(i64 days, date *out);

weekday date_weekday(date d);

// False when the result is outside the i32 years. date_add_months clamps the
// day to the new month: Jan 31 + 1 month is Feb 28 (29 in a leap year).
bool date_add_days(date d, i64 n, date *out);
bool date_add_months(date d, i64 n, date *out);

// The latest `first` on or before d, e.g. WEEKDAY_MON for ISO weeks.
bool date_start_of_week(date d, weekday first, date *out);
date date_start_of_month(date d);
date date_end_of_month(date d);

// English names; empty if out of range. Months are 1..12.
string weekday_short(weekday w); // "Mon"
string weekday_long(weekday w);  // "Monday"
string month_short(int month);   // "Jan"
string month_long(int month);    // "January"

// ---------------------------------------------------------------------------
// Times
// ---------------------------------------------------------------------------

typedef struct {
   u8 hour;   // 0..23
   u8 minute; // 0..59
   u8 second; // 0..59
   u32 nano;  // 0..999999999
} time_of_day;

// A date and time with no zone attached.
typedef struct {
   date date;
   time_of_day time;
} datetime;

// An instant: nanoseconds since 1970-01-01T00:00:00Z. Covers 1677 to 2262.
typedef struct {
   i64 ns;
} timestamp;

// A span of nanoseconds; negative is earlier.
typedef struct {
   i64 ns;
} duration;

int time_of_day_cmp(time_of_day a, time_of_day b);
int datetime_cmp(datetime a, datetime b);

// These saturate at the i64 limits (about 292 years).
duration duration_seconds(i64 n);
duration duration_millis(i64 n);
f64 duration_to_seconds(duration d);

// The system's wall clock. It can jump, so don't use it to measure elapsed
// time.
timestamp timestamp_now(void);
bool timestamp_add(timestamp t, duration d, timestamp *out);
duration timestamp_between(timestamp from,
                           timestamp to); // to - from, saturates

datetime datetime_utc(timestamp t);
// On a clock `offset_seconds` east of UTC.
bool datetime_at_offset(timestamp t, i64 offset_seconds, datetime *out);
// In the machine's time zone. False if the OS can't convert it (Windows
// refuses times before 1970).
bool datetime_local(timestamp t, datetime *out);

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------
// On failure, *err_at (if not NULL) is the offset of the first byte that
// doesn't fit.

// Exactly YYYY-MM-DD.
bool date_parse(string s, date *out, usize *err_at);

// RFC 3339: 2026-11-06T22:05:00Z, 2026-11-06T22:05:00.125+01:00. Date, time
// and offset are all required. Fraction digits past the ninth are dropped. A
// leap second (23:59:60 UTC at a month's end) becomes the next second. An
// instant outside timestamp's range fails with *err_at 0.
bool timestamp_parse_rfc3339(string s, timestamp *out, usize *err_at);

// ---------------------------------------------------------------------------
// Formatting
// ---------------------------------------------------------------------------
// Years have at least four digits, with a leading '-' when negative.
// Fractions of a second are written only when not zero, without trailing
// zeros.

string date_string(arena *a, date d);            // 2026-11-06
string datetime_string(arena *a, datetime dt);   // 2026-11-06T22:05:00.5
string timestamp_rfc3339(arena *a, timestamp t); // 2026-11-06T22:05:00.5Z

// strftime-like, independent of the C locale:
//
//     %Y year          %H hour 00..23      %a Mon      %F same as %Y-%m-%d
//     %y year 00..99   %M minute           %A Monday   %T same as %H:%M:%S
//     %m month 01..12  %S second           %b Jan      %% a '%'
//     %d day 01..31    %N nanoseconds,     %B January
//     %e day " 1".."31"   nine digits
//
// Anything else after a '%' is copied as is, '%' included.
string datetime_format(arena *a, datetime dt, string fmt);
void datetime_write(string_builder *sb, datetime dt, string fmt); // appends

#endif // DATETIME_H

// >>implementation
#if defined(DATETIME_IMPLEMENTATION) && !defined(DATETIME_IMPLEMENTED)
#define DATETIME_IMPLEMENTED

#include <time.h>

#define DT_NS_PER_SEC   1000000000LL
#define DT_SECS_PER_DAY 86400LL

// Quotient rounded towards negative infinity, for n > 0.
static i64 dt_div_floor(i64 x, i64 n) {
   return x / n - (x % n < 0);
}

// The remainder that goes with it, 0..n-1.
static i64 dt_mod_floor(i64 x, i64 n) {
   i64 r = x % n;
   return r < 0 ? r + n : r;
}

static int dt_cmp(i64 a, i64 b) {
   return (a > b) - (a < b);
}

// Dates

bool date_is_leap(i32 year) {
   return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

int date_days_in_month(i32 year, int month) {
   static const u8 days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
   if (month < 1 || month > 12)
      return 0;
   return days[month - 1] + (month == 2 && date_is_leap(year));
}

bool date_make(i32 year, int month, int day, date *out) {
   if (day < 1 || day > date_days_in_month(year, month))
      return false;
   *out = (date){year, (u8)month, (u8)day};
   return true;
}

bool date_valid(date d) {
   return d.day >= 1 && d.day <= date_days_in_month(d.year, d.month);
}

int date_cmp(date a, date b) {
   int c = dt_cmp(a.year, b.year);
   if (c == 0)
      c = dt_cmp(a.month, b.month);
   return c ? c : dt_cmp(a.day, b.day);
}

// Both conversions count in 400-year eras of 146097 days, with years starting
// on March 1 so that the leap day comes last. 719468 is the number of days
// from 0000-03-01 to 1970-01-01.

i64 date_to_days(date d) {
   i64 y = (i64)d.year - (d.month <= 2);
   i64 era = dt_div_floor(y, 400);
   i64 yoe = y - era * 400;                         // 0..399
   i64 mp = (d.month + 9) % 12;                     // March is 0
   i64 doy = (153 * mp + 2) / 5 + d.day - 1;        // 0..365
   i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy; // 0..146096
   return era * 146097 + doe - 719468;
}

bool date_from_days(i64 days, date *out) {
   if (days < DATE_MIN_DAY || days > DATE_MAX_DAY)
      return false;
   i64 z = days + 719468;
   i64 era = dt_div_floor(z, 146097);
   i64 doe = z - era * 146097;
   i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
   i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
   i64 mp = (5 * doy + 2) / 153;
   i64 month = mp < 10 ? mp + 3 : mp - 9;
   out->year = (i32)(yoe + era * 400 + (month <= 2));
   out->month = (u8)month;
   out->day = (u8)(doy - (153 * mp + 2) / 5 + 1);
   return true;
}

weekday date_weekday(date d) {
   i64 n = date_to_days(d) + WEEKDAY_THU; // 1970-01-01 was a Thursday
   return (weekday)dt_mod_floor(n, 7);
}

bool date_add_days(date d, i64 n, date *out) {
   i64 days = date_to_days(d);
   if (n < DATE_MIN_DAY - days || n > DATE_MAX_DAY - days)
      return false;
   return date_from_days(days + n, out);
}

bool date_add_months(date d, i64 n, date *out) {
   const i64 span = 12LL << 32; // every month there is, so the sum can't wrap
   if (n < -span || n > span)
      return false;
   i64 total = (i64)d.year * 12 + d.month - 1 + n;
   i64 year = dt_div_floor(total, 12);
   if (year < INT32_MIN || year > INT32_MAX)
      return false;
   int month = (int)(total - year * 12) + 1;
   int last = date_days_in_month((i32)year, month);
   return date_make((i32)year, month, d.day < last ? d.day : last, out);
}

bool date_start_of_week(date d, weekday first, date *out) {
   return date_add_days(d, -(((int)date_weekday(d) + 7 - (int)first) % 7), out);
}

date date_start_of_month(date d) {
   d.day = 1;
   return d;
}

date date_end_of_month(date d) {
   d.day = (u8)date_days_in_month(d.year, d.month);
   return d;
}

string weekday_long(weekday w) {
   static const char *const names[7] = {"Monday",   "Tuesday", "Wednesday",
                                        "Thursday", "Friday",  "Saturday",
                                        "Sunday"};
   return (unsigned)w < 7 ? string_view(names[w]) : (string){0};
}

string weekday_short(weekday w) {
   return string_prefix(weekday_long(w), 3);
}

string month_long(int month) {
   static const char *const names[12] = {
       "January", "February", "March",     "April",   "May",      "June",
       "July",    "August",   "September", "October", "November", "December"};
   return month >= 1 && month <= 12 ? string_view(names[month - 1])
                                    : (string){0};
}

string month_short(int month) {
   return string_prefix(month_long(month), 3);
}

// Times

int time_of_day_cmp(time_of_day a, time_of_day b) {
   int c = dt_cmp(a.hour * 3600 + a.minute * 60 + a.second,
                  b.hour * 3600 + b.minute * 60 + b.second);
   return c ? c : dt_cmp(a.nano, b.nano);
}

int datetime_cmp(datetime a, datetime b) {
   int c = date_cmp(a.date, b.date);
   return c ? c : time_of_day_cmp(a.time, b.time);
}

static duration dt_duration_scaled(i64 n, i64 scale) {
   if (n > INT64_MAX / scale)
      return (duration){INT64_MAX};
   if (n < INT64_MIN / scale)
      return (duration){INT64_MIN};
   return (duration){n * scale};
}

duration duration_seconds(i64 n) {
   return dt_duration_scaled(n, DT_NS_PER_SEC);
}

duration duration_millis(i64 n) {
   return dt_duration_scaled(n, 1000000);
}

f64 duration_to_seconds(duration d) {
   return (f64)d.ns / 1e9;
}

timestamp timestamp_now(void) {
   struct timespec ts = {0};
   timespec_get(&ts, TIME_UTC);
   return (timestamp){(i64)ts.tv_sec * DT_NS_PER_SEC + ts.tv_nsec};
}

bool timestamp_add(timestamp t, duration d, timestamp *out) {
   if (d.ns > 0 ? t.ns > INT64_MAX - d.ns : t.ns < INT64_MIN - d.ns)
      return false;
   out->ns = t.ns + d.ns;
   return true;
}

duration timestamp_between(timestamp from, timestamp to) {
   if (from.ns < 0 && to.ns > INT64_MAX + from.ns)
      return (duration){INT64_MAX};
   if (from.ns > 0 && to.ns < INT64_MIN + from.ns)
      return (duration){INT64_MIN};
   return (duration){to.ns - from.ns};
}

bool datetime_at_offset(timestamp t, i64 offset_seconds, datetime *out) {
   i64 secs = dt_div_floor(t.ns, DT_NS_PER_SEC);
   i64 nano = dt_mod_floor(t.ns, DT_NS_PER_SEC);

   // Split both into days and seconds before adding, so no offset overflows.
   i64 day = dt_div_floor(secs, DT_SECS_PER_DAY);
   i64 off_day = dt_div_floor(offset_seconds, DT_SECS_PER_DAY);
   i64 sod = dt_mod_floor(secs, DT_SECS_PER_DAY) +
             dt_mod_floor(offset_seconds, DT_SECS_PER_DAY);
   i64 carry = sod >= DT_SECS_PER_DAY;
   sod -= carry * DT_SECS_PER_DAY;

   if (!date_from_days(day + off_day + carry, &out->date))
      return false;
   out->time = (time_of_day){(u8)(sod / 3600), (u8)(sod / 60 % 60),
                             (u8)(sod % 60), (u32)nano};
   return true;
}

datetime datetime_utc(timestamp t) {
   datetime dt = {0};
   datetime_at_offset(t, 0, &dt); // every timestamp's date is in range
   return dt;
}

#ifndef _WIN32
// Strict -std=c11 hides this POSIX function in glibc's <time.h>. Declaring it
// again is harmless, and spares users from defining feature macros.
struct tm *localtime_r(const time_t *t, struct tm *out);
#endif

bool datetime_local(timestamp t, datetime *out) {
   i64 secs = dt_div_floor(t.ns, DT_NS_PER_SEC);
   time_t tt = (time_t)secs;
   struct tm tm;
   if ((i64)tt != secs) // 32-bit time_t
      return false;
#ifdef _WIN32
   if (localtime_s(&tm, &tt) != 0)
      return false;
#else
   if (localtime_r(&tt, &tm) == NULL)
      return false;
#endif
   out->date = (date){tm.tm_year + 1900, (u8)(tm.tm_mon + 1), (u8)tm.tm_mday};
   // tm_sec can be 60 on systems set up to count leap seconds.
   out->time = (time_of_day){(u8)tm.tm_hour, (u8)tm.tm_min,
                             (u8)(tm.tm_sec < 60 ? tm.tm_sec : 59),
                             datetime_utc(t).time.nano};
   return true;
}

// Parsing. The scanner remembers the first failure; later steps are no-ops.

typedef struct {
   string s;
   usize at;
   bool failed;
   usize err_at;
} dt_scan;

static void dt_fail(dt_scan *p, usize at) {
   if (!p->failed) {
      p->failed = true;
      p->err_at = at;
   }
}

// The byte at the cursor, or '\0' at the end.
static char dt_peek(const dt_scan *p) {
   return p->at < p->s.len ? p->s.data[p->at] : '\0';
}

static bool dt_is_digit(char c) {
   return c >= '0' && c <= '9';
}

// Exactly n digits, with a value in lo..hi.
static int dt_num(dt_scan *p, int n, int lo, int hi) {
   usize start = p->at;
   int v = 0;
   for (int i = 0; i < n && !p->failed; i++) {
      if (!dt_is_digit(dt_peek(p))) {
         dt_fail(p, p->at);
         return lo;
      }
      v = v * 10 + (p->s.data[p->at++] - '0');
   }
   if (p->failed)
      return lo;
   if (v < lo || v > hi) {
      dt_fail(p, start);
      return lo;
   }
   return v;
}

static void dt_expect(dt_scan *p, char c) {
   if (p->failed)
      return;
   if (p->at < p->s.len && p->s.data[p->at] == c)
      p->at++;
   else
      dt_fail(p, p->at);
}

static date dt_scan_date(dt_scan *p) {
   int year = dt_num(p, 4, 0, 9999);
   dt_expect(p, '-');
   int month = dt_num(p, 2, 1, 12);
   dt_expect(p, '-');
   int day = dt_num(p, 2, 1, date_days_in_month(year, month));
   return (date){year, (u8)month, (u8)day};
}

static bool dt_scan_done(dt_scan *p, usize *err_at) {
   if (p->at != p->s.len)
      dt_fail(p, p->at);
   if (p->failed && err_at)
      *err_at = p->err_at;
   return !p->failed;
}

bool date_parse(string s, date *out, usize *err_at) {
   dt_scan p = {.s = s};
   date d = dt_scan_date(&p);
   if (!dt_scan_done(&p, err_at))
      return false;
   *out = d;
   return true;
}

bool timestamp_parse_rfc3339(string s, timestamp *out, usize *err_at) {
   dt_scan p = {.s = s};
   date d = dt_scan_date(&p);
   dt_expect(&p, dt_peek(&p) == 't' ? 't' : 'T');
   int hour = dt_num(&p, 2, 0, 23);
   dt_expect(&p, ':');
   int minute = dt_num(&p, 2, 0, 59);
   dt_expect(&p, ':');
   usize second_at = p.at;
   int second = dt_num(&p, 2, 0, 60);

   i64 nano = 0;
   if (!p.failed && dt_peek(&p) == '.') {
      usize dot = p.at++;
      i64 scale = DT_NS_PER_SEC;
      for (; dt_is_digit(dt_peek(&p)); p.at++) {
         scale /= 10; // 0 past the ninth digit
         nano += (p.s.data[p.at] - '0') * scale;
      }
      if (p.at == dot + 1)
         dt_fail(&p, dot);
   }

   i64 offset = 0;
   char zone = dt_peek(&p);
   if (p.failed) {
      // keep the first error
   } else if (zone == 'Z' || zone == 'z') {
      p.at++;
   } else if (zone == '+' || zone == '-') {
      p.at++;
      int h = dt_num(&p, 2, 0, 23);
      dt_expect(&p, ':');
      int m = dt_num(&p, 2, 0, 59);
      offset = h * 3600 + m * 60;
      if (zone == '-')
         offset = -offset;
   } else {
      dt_fail(&p, p.at);
   }
   if (!dt_scan_done(&p, err_at))
      return false;

   // In UTC, to the minute.
   i64 secs =
       date_to_days(d) * DT_SECS_PER_DAY + hour * 3600 + minute * 60 - offset;
   if (second == 60) {
      // Leap seconds are only ever added after 23:59:59 on a month's last day.
      i64 day = dt_div_floor(secs, DT_SECS_PER_DAY);
      date utc = d;
      date_from_days(day, &utc);
      if (secs - day * DT_SECS_PER_DAY != DT_SECS_PER_DAY - 60 ||
          utc.day != date_days_in_month(utc.year, utc.month)) {
         if (err_at)
            *err_at = second_at;
         return false;
      }
   }
   secs += second;

   // For negative times count nanoseconds back from the next second, so that
   // INT64_MIN can be reached without overflowing on the way.
   if (secs < 0) {
      secs++;
      nano -= DT_NS_PER_SEC;
   }
   i64 max = INT64_MAX / DT_NS_PER_SEC;
   if (secs > max || secs < -max ||
       (secs == max && nano > INT64_MAX % DT_NS_PER_SEC) ||
       (secs == -max && nano < INT64_MIN % DT_NS_PER_SEC)) {
      if (err_at)
         *err_at = 0;
      return false;
   }
   out->ns = secs * DT_NS_PER_SEC + nano;
   return true;
}

// Formatting

static void dt_write_year(string_builder *sb, i32 year) {
   i64 y = year;
   sb_appendf(sb, "%s%04lld", y < 0 ? "-" : "", (long long)(y < 0 ? -y : y));
}

static void dt_write_date(string_builder *sb, date d) {
   dt_write_year(sb, d.year);
   sb_appendf(sb, "-%02d-%02d", d.month, d.day);
}

static void dt_write_time(string_builder *sb, time_of_day t) {
   sb_appendf(sb, "%02d:%02d:%02d", t.hour, t.minute, t.second);
}

static void dt_write_iso(string_builder *sb, datetime dt) {
   dt_write_date(sb, dt.date);
   sb_push(sb, 'T');
   dt_write_time(sb, dt.time);
   if (dt.time.nano > 0) {
      u32 frac = dt.time.nano;
      int digits = 9;
      for (; frac % 10 == 0; frac /= 10)
         digits--;
      sb_appendf(sb, ".%0*lu", digits, (unsigned long)frac);
   }
}

string date_string(arena *a, date d) {
   string_builder sb = sb_init(a);
   dt_write_date(&sb, d);
   return sb_string(&sb);
}

string datetime_string(arena *a, datetime dt) {
   string_builder sb = sb_init(a);
   dt_write_iso(&sb, dt);
   return sb_string(&sb);
}

string timestamp_rfc3339(arena *a, timestamp t) {
   string_builder sb = sb_init(a);
   dt_write_iso(&sb, datetime_utc(t));
   sb_push(&sb, 'Z');
   return sb_string(&sb);
}

void datetime_write(string_builder *sb, datetime dt, string fmt) {
   for (usize i = 0; i < fmt.len; i++) {
      char c = fmt.data[i];
      if (c != '%' || i + 1 == fmt.len) {
         sb_push(sb, c);
         continue;
      }
      c = fmt.data[++i];
      switch (c) {
      case 'Y':
         dt_write_year(sb, dt.date.year);
         break;
      case 'y':
         sb_appendf(sb, "%02d", (int)dt_mod_floor(dt.date.year, 100));
         break;
      case 'm':
         sb_appendf(sb, "%02d", dt.date.month);
         break;
      case 'd':
         sb_appendf(sb, "%02d", dt.date.day);
         break;
      case 'e':
         sb_appendf(sb, "%2d", dt.date.day);
         break;
      case 'H':
         sb_appendf(sb, "%02d", dt.time.hour);
         break;
      case 'M':
         sb_appendf(sb, "%02d", dt.time.minute);
         break;
      case 'S':
         sb_appendf(sb, "%02d", dt.time.second);
         break;
      case 'N':
         sb_appendf(sb, "%09lu", (unsigned long)dt.time.nano);
         break;
      case 'a':
         sb_append(sb, weekday_short(date_weekday(dt.date)));
         break;
      case 'A':
         sb_append(sb, weekday_long(date_weekday(dt.date)));
         break;
      case 'b':
         sb_append(sb, month_short(dt.date.month));
         break;
      case 'B':
         sb_append(sb, month_long(dt.date.month));
         break;
      case 'F':
         dt_write_date(sb, dt.date);
         break;
      case 'T':
         dt_write_time(sb, dt.time);
         break;
      case '%':
         sb_push(sb, '%');
         break;
      default:
         sb_push(sb, '%');
         sb_push(sb, c);
         break;
      }
   }
}

string datetime_format(arena *a, datetime dt, string fmt) {
   string_builder sb = sb_init(a);
   datetime_write(&sb, dt, fmt);
   return sb_string(&sb);
}

#endif // DATETIME_IMPLEMENTATION

/*
 * Ported from Blood (https://github.com/anomalyco/blood), commit c51c369:
 *
 * MIT License
 *
 * Copyright (c) 2026 Anomaly
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
