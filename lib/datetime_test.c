// Most cases come from Blood's std/time_tests.blood; see datetime.h.
#define BASE_IMPLEMENTATION
#define DATETIME_IMPLEMENTATION
#include "datetime.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static int failures;

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

static void check_str(int line, string got, const char *want) {
   if (!string_eq(got, string_view(want))) {
      fprintf(stderr, "%s:%d: got \"" STR_FMT "\", want \"%s\"\n", __FILE__,
              line, STR_ARG(got), want);
      failures++;
   }
}

#define CHECK_STR(got, want) check_str(__LINE__, (got), (want))

static int test_report(const char *name) {
   if (failures) {
      fprintf(stderr, "%s: %d failure(s)\n", name, failures);
      return 1;
   }
   printf("%s: ok\n", name);
   return 0;
}

static arena a;

static date ymd(i32 year, int month, int day) {
   return (date){year, (u8)month, (u8)day};
}

static bool date_is(date d, i32 year, int month, int day) {
   return date_cmp(d, ymd(year, month, day)) == 0;
}

static void test_dates(void) {
   CHECK(!date_is_leap(1900) && date_is_leap(2000) && date_is_leap(2024));
   CHECK(!date_is_leap(2100) && date_is_leap(0) && date_is_leap(-4));
   CHECK(!date_is_leap(-100) && date_is_leap(-400));
   CHECK(date_is_leap(INT32_MIN) && !date_is_leap(INT32_MAX));
   CHECK(date_days_in_month(2024, 2) == 29 &&
         date_days_in_month(2023, 2) == 28);
   CHECK(date_days_in_month(2024, 0) == 0 && date_days_in_month(2024, 13) == 0);

   date d = ymd(1, 2, 3);
   CHECK(!date_make(2023, 2, 29, &d) && !date_make(2024, 4, 31, &d));
   CHECK(!date_make(2024, 0, 1, &d) && !date_make(2024, 13, 1, &d));
   CHECK(!date_make(2024, 1, 0, &d) && !date_make(2024, 257, 1, &d));
   CHECK(date_is(d, 1, 2, 3)); // untouched by failures
   CHECK(date_make(2024, 2, 29, &d) && date_is(d, 2024, 2, 29));
   CHECK(date_valid(d) && !date_valid(ymd(2023, 2, 29)));
   CHECK(!date_valid((date){0}));

   CHECK(date_cmp(ymd(-1, 12, 31), ymd(0, 1, 1)) < 0);
   CHECK(date_cmp(ymd(2024, 2, 1), ymd(2024, 1, 31)) > 0);
   CHECK(date_cmp(ymd(INT32_MIN, 1, 1), ymd(INT32_MAX, 1, 1)) < 0);
}

static void test_days(void) {
   CHECK(date_to_days(ymd(1970, 1, 1)) == 0);
   CHECK(date_to_days(ymd(2024, 2, 29)) == 19782);
   CHECK(date_to_days(ymd(INT32_MIN, 1, 1)) == DATE_MIN_DAY);
   CHECK(date_to_days(ymd(INT32_MAX, 12, 31)) == DATE_MAX_DAY);

   // Step through more than two whole 400-year cycles, across year 0.
   date want = ymd(-401, 1, 1);
   weekday wd = date_weekday(want);
   i64 end = date_to_days(ymd(2401, 1, 1));
   for (i64 n = date_to_days(want); n < end; n++) {
      date got;
      if (!date_from_days(n, &got) || date_cmp(got, want) != 0 ||
          date_to_days(got) != n || date_weekday(got) != wd) {
         CHECK(!"day round trip");
         break;
      }
      wd = (weekday)((wd + 1) % 7);
      if (++want.day > date_days_in_month(want.year, want.month)) {
         want.day = 1;
         if (++want.month > 12) {
            want.month = 1;
            want.year++;
         }
      }
   }

   date d = {0};
   for (i64 i = 0; i <= 200; i++) {
      CHECK(date_from_days(DATE_MIN_DAY + i, &d));
      CHECK(date_to_days(d) == DATE_MIN_DAY + i);
      CHECK(date_from_days(DATE_MAX_DAY - i, &d));
      CHECK(date_to_days(d) == DATE_MAX_DAY - i);
   }
   CHECK(date_from_days(DATE_MIN_DAY, &d) && date_is(d, INT32_MIN, 1, 1));
   CHECK(date_from_days(DATE_MAX_DAY, &d) && date_is(d, INT32_MAX, 12, 31));
   CHECK(!date_from_days(DATE_MIN_DAY - 1, &d));
   CHECK(!date_from_days(DATE_MAX_DAY + 1, &d));
   CHECK(!date_from_days(INT64_MIN, &d) && !date_from_days(INT64_MAX, &d));

   CHECK(date_weekday(ymd(1970, 1, 1)) == WEEKDAY_THU);
   CHECK(date_weekday(ymd(1969, 12, 31)) == WEEKDAY_WED);
   CHECK(date_weekday(ymd(INT32_MIN, 1, 1)) == WEEKDAY_TUE);
}

static bool add_days_is(date d, i64 n, i32 year, int month, int day) {
   return date_add_days(d, n, &d) && date_is(d, year, month, day);
}

static bool add_months_is(date d, i64 n, i32 year, int month, int day) {
   return date_add_months(d, n, &d) && date_is(d, year, month, day);
}

static void test_date_arithmetic(void) {
   date min = ymd(INT32_MIN, 1, 1), max = ymd(INT32_MAX, 12, 31), d;

   CHECK(add_days_is(ymd(2024, 2, 28), 1, 2024, 2, 29));
   CHECK(add_days_is(ymd(2024, 1, 1), -1, 2023, 12, 31));
   CHECK(add_days_is(min, DATE_MAX_DAY - DATE_MIN_DAY, INT32_MAX, 12, 31));
   CHECK(!date_add_days(min, -1, &d) && !date_add_days(max, 1, &d));
   CHECK(!date_add_days(min, INT64_MIN, &d));
   CHECK(!date_add_days(max, INT64_MAX, &d));

   date mid = ymd(2024, 3, 15);
   CHECK(add_months_is(mid, 0, 2024, 3, 15));
   CHECK(add_months_is(mid, 10, 2025, 1, 15));
   CHECK(add_months_is(mid, -3, 2023, 12, 15));
   CHECK(add_months_is(mid, -24, 2022, 3, 15));
   CHECK(add_months_is(ymd(2024, 1, 31), 1, 2024, 2, 29));
   CHECK(add_months_is(ymd(2023, 1, 31), 1, 2023, 2, 28));
   CHECK(add_months_is(ymd(2024, 3, 31), -1, 2024, 2, 29));
   CHECK(add_months_is(ymd(2024, 2, 29), 12, 2025, 2, 28));
   CHECK(add_months_is(ymd(2024, 2, 29), 48, 2028, 2, 29));
   CHECK(add_months_is(ymd(1, 1, 15), -1, 0, 12, 15));
   CHECK(add_months_is(ymd(0, 1, 15), -1, -1, 12, 15));
   CHECK(add_months_is(ymd(-1, 12, 15), 1, 0, 1, 15));
   CHECK(add_months_is(max, 0, INT32_MAX, 12, 31));
   CHECK(!date_add_months(max, 1, &d) && !date_add_months(min, -1, &d));
   CHECK(add_months_is(ymd(INT32_MIN, 1, 31), 1, INT32_MIN, 2, 29));
   const i64 span = 51539607551; // from the first month to the last
   CHECK(add_months_is(min, span, INT32_MAX, 12, 1));
   CHECK(!date_add_months(min, span + 1, &d));
   CHECK(add_months_is(max, -span, INT32_MIN, 1, 31));
   CHECK(!date_add_months(max, -span - 1, &d));
   CHECK(!date_add_months(mid, INT64_MAX, &d));
   CHECK(!date_add_months(mid, INT64_MIN, &d));

   // 2026-11-06 is a Friday.
   CHECK(date_start_of_week(ymd(2026, 11, 6), WEEKDAY_MON, &d));
   CHECK(date_is(d, 2026, 11, 2));
   CHECK(date_start_of_week(ymd(2026, 11, 6), WEEKDAY_SUN, &d));
   CHECK(date_is(d, 2026, 11, 1));
   CHECK(date_start_of_week(ymd(2026, 11, 6), WEEKDAY_FRI, &d));
   CHECK(date_is(d, 2026, 11, 6));
   CHECK(!date_start_of_week(min, WEEKDAY_MON, &d)); // a Tuesday
   CHECK(date_is(date_start_of_month(mid), 2024, 3, 1));
   CHECK(date_is(date_end_of_month(ymd(2024, 2, 3)), 2024, 2, 29));
}

static void test_names(void) {
   CHECK_STR(weekday_short(WEEKDAY_MON), "Mon");
   CHECK_STR(weekday_long(WEEKDAY_WED), "Wednesday");
   CHECK_STR(weekday_long(WEEKDAY_SUN), "Sunday");
   CHECK_STR(weekday_long((weekday)7), "");
   CHECK_STR(month_short(1), "Jan");
   CHECK_STR(month_short(5), "May");
   CHECK_STR(month_long(9), "September");
   CHECK_STR(month_long(12), "December");
   CHECK_STR(month_short(0), "");
   CHECK_STR(month_long(13), "");
}

static void test_durations(void) {
   CHECK(duration_seconds(-12).ns == -12000000000);
   CHECK(duration_millis(345).ns == 345000000);
   CHECK(duration_seconds(INT64_MAX).ns == INT64_MAX);
   CHECK(duration_seconds(INT64_MIN).ns == INT64_MIN);
   CHECK(duration_to_seconds(duration_millis(-1500)) == -1.5);

   timestamp min = {INT64_MIN}, max = {INT64_MAX}, t = {5};
   CHECK(timestamp_between(min, max).ns == INT64_MAX);
   CHECK(timestamp_between(max, min).ns == INT64_MIN);
   CHECK(timestamp_between(min, min).ns == 0);
   CHECK(timestamp_between((timestamp){0}, min).ns == INT64_MIN);
   CHECK(timestamp_between((timestamp){-1}, max).ns == INT64_MAX);
   CHECK(timestamp_between((timestamp){7}, (timestamp){4}).ns == -3);
   CHECK(!timestamp_add(max, (duration){1}, &t) && t.ns == 5);
   CHECK(!timestamp_add(min, (duration){-1}, &t));
   CHECK(timestamp_add(max, (duration){INT64_MIN}, &t) && t.ns == -1);
   CHECK(timestamp_add(min, (duration){INT64_MAX}, &t) && t.ns == -1);
}

static void check_offset(int line, i64 ns, i64 offset, const char *want) {
   datetime dt;
   CHECK(datetime_at_offset((timestamp){ns}, offset, &dt));
   check_str(line, datetime_string(&a, dt), want);
}

static void test_zones(void) {
   datetime dt;
#define AT(ns, offset, want) check_offset(__LINE__, ns, offset, want)
   AT(0, 0, "1970-01-01T00:00:00");
   AT(-1, 0, "1969-12-31T23:59:59.999999999");
   AT(INT64_MAX, 7200, "2262-04-12T01:47:16.854775807");
   AT(INT64_MIN, -28800, "1677-09-20T16:12:43.145224192");
   AT(0, 86400, "1970-01-02T00:00:00");
   AT(0, -86401, "1969-12-30T23:59:59");
   AT(0, 8640000, "1970-04-11T00:00:00");
   CHECK(!datetime_at_offset((timestamp){INT64_MAX}, INT64_MAX, &dt));
   CHECK(!datetime_at_offset((timestamp){INT64_MIN}, INT64_MIN, &dt));

   datetime x = datetime_utc((timestamp){0}), y = datetime_utc((timestamp){1});
   CHECK(datetime_cmp(x, y) < 0 && datetime_cmp(y, x) > 0);
   CHECK(datetime_cmp(x, x) == 0);

   // Against the C library, in whatever zone this machine is in.
   for (i64 secs = 0; secs < 4102444800; secs += 86400 * 45 + 12345) {
      time_t t = (time_t)secs;
      struct tm *tm = localtime(&t);
      char want[64];
      strftime(want, sizeof(want), "%Y-%m-%dT%H:%M:%S.5", tm);
      CHECK(datetime_local((timestamp){secs * 1000000000 + 500000000}, &dt));
      CHECK_STR(datetime_string(&a, dt), want);
      strftime(want, sizeof(want), "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
      CHECK_STR(timestamp_rfc3339(&a, (timestamp){secs * 1000000000}), want);
   }

   i64 before = (i64)time(NULL), now = timestamp_now().ns / 1000000000;
   CHECK(now >= before - 1 && now <= (i64)time(NULL) + 1);
}

// Offset of the error, or -1 if it parsed.
static i64 rfc_err(string s) {
   timestamp t = {42};
   usize at = 999;
   if (timestamp_parse_rfc3339(s, &t, &at))
      return -1;
   CHECK(t.ns == 42);
   CHECK(!timestamp_parse_rfc3339(s, &t, NULL));
   return (i64)at;
}

static void test_parse_rfc3339(void) {
   static const struct {
      const char *s;
      i64 ns;
   } good[] = {
       {"1677-09-21T00:12:43.145224193Z", INT64_MIN + 1},
       {"1677-09-21T00:12:43.999999999Z", -9223372036000000001},
       {"1677-09-21T00:12:44Z", -9223372036000000000},
       {"1969-12-31T23:59:59.999999999Z", -1},
       {"1970-01-01T00:00:00.123456789999-00:00", 123456789},
       {"2000-02-29T00:00:00Z", 951782400000000000},
       {"1677-09-20T23:12:43.145224192-01:00", INT64_MIN},
       {"2262-04-12T00:47:16.854775807+01:00", INT64_MAX},
       {"1970-01-01T00:00:00.5+01:00", -3599500000000},
       {"1969-12-31T23:59:60.5Z", 500000000},
       {"1970-01-01T00:00:00-00:00", 0},
       {"1970-01-01T00:00:00.123456789999999Z", 123456789},
       {"1969-12-31T23:59:59.5Z", -500000000},
       {"1970-01-01t00:00:00z", 0},
       {"1970-01-01T00:00:00.1Z", 100000000},
       {"1970-01-01T00:00:00.12z", 120000000},
       {"1970-01-01T00:00:00.123Z", 123000000},
       {"1970-01-01T00:00:00.1234Z", 123400000},
       {"1970-01-01T00:00:00.12345Z", 123450000},
       {"1970-01-01T00:00:00.123456z", 123456000},
       {"1970-01-01T00:00:00.1234567Z", 123456700},
       {"1970-01-01T00:00:00.12345678Z", 123456780},
       {"1970-01-01T00:00:00.123456789z", 123456789},
       {"1970-01-01T05:30:00+05:30", 0},
       {"1969-12-31T20:00:00-04:00", 0},
       {"1990-12-31T23:59:60Z", 662688000000000000},
       {"1990-12-31T15:59:60-08:00", 662688000000000000},
       {"1991-01-01T00:59:60+01:00", 662688000000000000},
       {"2016-12-31T18:29:60-05:30", 1483228800000000000},
       {"2024-02-29T23:59:60Z", 1709251200000000000},
       {"2023-02-28T23:59:60Z", 1677628800000000000},
   };
   for (usize i = 0; i < ARRAY_SIZE(good); i++) {
      timestamp t = {0};
      if (!timestamp_parse_rfc3339(string_view(good[i].s), &t, NULL) ||
          t.ns != good[i].ns) {
         fprintf(stderr, "%s: got %lld\n", good[i].s, (long long)t.ns);
         failures++;
      }
   }

   static const struct {
      const char *s;
      i64 at;
   } bad[] = {
       {"1900-02-29T00:00:00Z", 8},
       {"2100-02-29T00:00:00Z", 8},
       {"2024-02-30T00:00:00Z", 8},
       {"2026-04-31T00:00:00Z", 8},
       {"2026-00-01T00:00:00Z", 5},
       {"2026-13-01T00:00:00Z", 5},
       {"2026-01-00T00:00:00Z", 8},
       {"2026-01-01T24:00:00Z", 11},
       {"2026-01-01T00:00:00.Z", 19},
       {"1677-09-21T00:12:43.145224191Z", 0},
       {"2262-04-11T23:47:16.854775808Z", 0},
       {"2026-13-01T00:00:00.Z", 5},
       {"2024-02-30T2x:00:00Z", 8},
       {"2026-01-01T24", 11},
       {"2026-01-01T24x00:00Z", 11},
       {"2026-01-01T00:61X", 14},
       {"2026-01-01T00:00:61X", 17},
       {"2026-01-01T00:00:00+24:00", 20},
       {"2026-01-01T00:00:00-24:00", 20},
       {"2026-01-01T00:00:00+24:60", 20},
       {"2026-01-01T00:00:00+24", 20},
       {"2026-01-01T00:00:00.5+00:60", 25},
       {"2026-01-01T00:00:00.5-00:60", 25},
       {"2016-12-31T12:34:60X", 19},
       {"2016-12-31T12:34:60+24:00", 20},
       {"2016-12-31T12:34:60Z", 17},
       {"2026-11-06 22:05:09Z", 10},
       {"2026-11-06T22:05:09.12aZ", 22},
       {"2026-11-06T22:05:09.12345aZ", 25},
       {"2026-11-06T22:05:09.12345678aZ", 28},
       {"2026-11-06T22:05:09.123456789X", 29},
       {"2026-11-06T22:05:09+05-30", 22},
       {"2026-11-06T22:05:09", 19},
       {"2016-12-31T23:58:60Z", 17},
       {"2016-12-31T23:59:60+01:00", 17},
       {"2016-12-31T23:59:60-01:00", 17},
       {"2026-06-15T23:59:60Z", 17},
       {"2024-02-28T23:59:60Z", 17},
       {"2016-12-31T23:59:61Z", 17},
       {"1677-09-21T00:12:43Z", 0},
       {"1677-09-21T00:12:42.999999999Z", 0},
       {"2262-04-11T23:47:17Z", 0},
       {"0000-01-01T00:00:00Z", 0},
       {"9999-12-31T23:59:59.999999999Z", 0},
       {"1677-09-20T23:12:43.145224191-01:00", 0},
       {"2262-04-12T00:47:16.854775808+01:00", 0},
       {"", 0},
       {"2026-11-06", 10},
       {"2026-01-01T00:00:00Zextra", 20},
       {"2026-01-01T00:00:00.5aZ", 21},
       {"2026-01-01T00:00:00+00:60", 23},
   };
   for (usize i = 0; i < ARRAY_SIZE(bad); i++) {
      i64 at = rfc_err(string_view(bad[i].s));
      if (at != bad[i].at) {
         fprintf(stderr, "%s: error at %lld, want %lld\n", bad[i].s,
                 (long long)at, (long long)bad[i].at);
         failures++;
      }
   }
   CHECK(rfc_err(S("2026-01-01T00:00:00Z\0")) == 20);

   // Every prefix is an error at its end, without reading past it.
   static const char full[] = "2026-11-06T22:05:09.5+01:00";
   for (usize n = 0; n < sizeof(full) - 1; n++) {
      char *s = (char *)malloc(n + 1); // exact size, for the sanitizers
      memcpy(s, full, n);
      i64 want = n == 20 ? 19 : (i64)n; // a '.' with no digits
      CHECK(rfc_err(string_view_bytes(n ? s : "", n)) == want);
      free(s);
   }
}

static void test_parse_date(void) {
   static const char *const good[] = {"0000-01-01", "0000-02-29", "1970-01-01",
                                      "2000-02-29", "2024-02-29", "2026-04-30",
                                      "2026-11-06", "2026-12-31", "9999-12-31"};
   for (usize i = 0; i < ARRAY_SIZE(good); i++) {
      date d = {0};
      CHECK(date_parse(string_view(good[i]), &d, NULL));
      CHECK_STR(date_string(&a, d), good[i]);
   }

   static const struct {
      const char *s;
      usize at;
   } bad[] = {
       {"", 0},
       {"202", 3},
       {"2026", 4},
       {"2026-", 5},
       {"2026-02", 7},
       {"2026-02-", 8},
       {"2026-02-2", 9},
       {"2026/02/28", 4},
       {"2026-02/28", 7},
       {"202a-02-28", 3},
       {"2026-00-10", 5},
       {"2026-13-10", 5},
       {"2026-01-00", 8},
       {"2026-01-32", 8},
       {"2026-04-31", 8},
       {"1900-02-29", 8},
       {"2023-02-29", 8},
       {"2026-02-29xyz", 8},
       {"2026-02-28 ", 10},
       {"2026-11-06T00:00:00Z", 10},
       {" 2026-01-01", 0},
       {"+2026-01-01", 0},
       {"-0001-03-05", 0},
       {"10000-01-01", 4},
       {"2026-1-01", 6},
   };
   for (usize i = 0; i < ARRAY_SIZE(bad); i++) {
      date d;
      usize at = 999;
      CHECK(!date_parse(string_view(bad[i].s), &d, &at));
      CHECK(at == bad[i].at);
   }
}

static void test_format(void) {
#define RFC(ns) timestamp_rfc3339(&a, (timestamp){ns})
   CHECK_STR(RFC(0), "1970-01-01T00:00:00Z");
   CHECK_STR(RFC(INT64_MIN), "1677-09-21T00:12:43.145224192Z");
   CHECK_STR(RFC(INT64_MAX), "2262-04-11T23:47:16.854775807Z");
   CHECK_STR(RFC(1), "1970-01-01T00:00:00.000000001Z");
   CHECK_STR(RFC(10), "1970-01-01T00:00:00.00000001Z");
   CHECK_STR(RFC(1000000), "1970-01-01T00:00:00.001Z");
   CHECK_STR(RFC(100000000), "1970-01-01T00:00:00.1Z");
   CHECK_STR(RFC(1793999100123400000), "2026-11-06T21:05:00.1234Z");

   datetime dt = {{-44, 3, 15}, {12, 34, 56, 125000000}};
   CHECK_STR(datetime_string(&a, dt), "-0044-03-15T12:34:56.125");
   CHECK_STR(date_string(&a, ymd(-1, 3, 5)), "-0001-03-05");
   CHECK_STR(date_string(&a, ymd(10000, 7, 4)), "10000-07-04");
   CHECK_STR(date_string(&a, ymd(INT32_MIN, 1, 1)), "-2147483648-01-01");
   CHECK_STR(date_string(&a, ymd(INT32_MAX, 12, 31)), "2147483647-12-31");

#define FMT(dt, fmt) datetime_format(&a, dt, S(fmt))
   dt = (datetime){{1994, 11, 6}, {8, 49, 37, 42000}};
   CHECK_STR(FMT(dt, ""), "");
   CHECK_STR(FMT(dt, "%FT%TZ"), "1994-11-06T08:49:37Z");
   CHECK_STR(FMT(dt, "%Y%m%d %H:%M"), "19941106 08:49");
   CHECK_STR(FMT(dt, "%a, %d %b %Y %T GMT"), "Sun, 06 Nov 1994 08:49:37 GMT");
   CHECK_STR(FMT(dt, "%A, %d-%b-%y %T GMT"), "Sunday, 06-Nov-94 08:49:37 GMT");
   CHECK_STR(FMT(dt, "%a %b %e %T %Y"), "Sun Nov  6 08:49:37 1994");
   CHECK_STR(FMT(dt, "%A, %B %d, %Y %T.%N"),
             "Sunday, November 06, 1994 08:49:37.000042000");
   CHECK_STR(FMT(dt, "100%% %% %%%% %"), "100% % %% %");
   CHECK_STR(FMT(dt, "%%%"), "%%");
   CHECK_STR(FMT(dt, "café %Y %q %é %🎉"), "café 1994 %q %é %🎉");

   string_builder sb = sb_init(&a);
   sb_append(&sb, S("at="));
   dt.date.day = 16;
   datetime_write(&sb, dt, S("%a %b %e %H:%M:%S"));
   CHECK_STR(sb_string(&sb), "at=Wed Nov 16 08:49:37");

   dt.date = ymd(-1, 1, 5);
   CHECK_STR(FMT(dt, "%Y %y"), "-0001 99");
   dt.date = ymd(0, 2, 29);
   CHECK_STR(FMT(dt, "%Y %y %F"), "0000 00 0000-02-29");
   dt.date = ymd(INT32_MIN, 1, 1);
   CHECK_STR(FMT(dt, "%Y %y"), "-2147483648 52");
   dt.date = ymd(INT32_MAX, 12, 31);
   CHECK_STR(FMT(dt, "%Y %y"), "2147483647 47");
}

int main(void) {
   test_dates();
   test_days();
   test_date_arithmetic();
   test_names();
   test_durations();
   test_zones();
   test_parse_rfc3339();
   test_parse_date();
   test_format();
   arena_release(&a);
   return test_report("datetime_test");
}
