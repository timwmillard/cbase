// Most cases come from the tests of Blood's humanize package; see humanize.h.
#define BASE_IMPLEMENTATION
#define DATETIME_IMPLEMENTATION
#define HUMANIZE_IMPLEMENTATION
#include "humanize.h"

#include <float.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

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

static void test_dates(void) {
   CHECK_STR(humanize_weekday_narrow(WEEKDAY_MON), "M");
   CHECK_STR(humanize_weekday_narrow(WEEKDAY_SUN), "S");
   CHECK_STR(humanize_month_narrow(1), "J");
   CHECK_STR(humanize_month_narrow(12), "D");
   CHECK_STR(humanize_month_narrow(13), "");
   CHECK_STR(humanize_date(&a, ymd(2026, 12, 5)), "Dec 5");
   CHECK_STR(humanize_date(&a, ymd(INT32_MIN, 1, 1)), "Jan 1");

#define RANGE(x, y, sep) humanize_date_range(&a, x, y, S(sep))
   date dec20 = ymd(2026, 12, 20), dec26 = ymd(2026, 12, 26);
   date nov29 = ymd(2026, 11, 29), dec4 = ymd(2026, 12, 4);
   date dec29 = ymd(2026, 12, 29), jan4 = ymd(2027, 1, 4);
   CHECK_STR(RANGE(dec20, dec20, "-"), "Dec 20");
   CHECK_STR(RANGE(dec20, dec26, "-"), "Dec 20-26");
   CHECK_STR(RANGE(dec26, dec20, "-"), "Dec 20-26");
   CHECK_STR(RANGE(nov29, dec4, " - "), "Nov 29 - Dec 4");
   CHECK_STR(RANGE(dec29, jan4, "-"), "Dec 29, 2026-Jan 4, 2027");
   CHECK_STR(RANGE(jan4, dec29, "-"), "Dec 29, 2026-Jan 4, 2027");
   CHECK_STR(RANGE(dec20, ymd(2027, 12, 20), "-"), "Dec 20, 2026-Dec 20, 2027");
   CHECK_STR(RANGE(ymd(-44, 3, 1), ymd(-44, 3, 15), "-"), "Mar 1-15");
   CHECK_STR(RANGE(ymd(INT32_MAX, 12, 31), ymd(INT32_MIN, 1, 1), " - "),
             "Jan 1, -2147483648 - Dec 31, 2147483647");
}

#define SECS(n) ((n) * 1000000000LL)
#define DAY     86400LL

static void test_relative_time(void) {
   static const struct {
      i64 ns;
      const char *want;
   } cases[] = {
       {0, "just now"},
       {1, "just now"},
       {-1, "just now"},
       {59999999999, "just now"},
       {-59999999999, "just now"},
       {SECS(-60), "1 minute ago"},
       {SECS(60), "in 1 minute"},
       {-119999999999, "1 minute ago"},
       {SECS(-120), "2 minutes ago"},
       {SECS(120), "in 2 minutes"},
       {SECS(-3599), "59 minutes ago"},
       {SECS(3599), "in 59 minutes"},
       {SECS(-3600), "1 hour ago"},
       {SECS(3600), "in 1 hour"},
       {SECS(-7199), "1 hour ago"},
       {SECS(-7200), "2 hours ago"},
       {SECS(86399), "in 23 hours"},
       {SECS(-DAY), "1 day ago"},
       {SECS(DAY), "in 1 day"},
       {SECS(-(2 * DAY)), "2 days ago"},
       {SECS(-(7 * DAY)), "7 days ago"},
       {SECS(-(30 * DAY - 1)), "29 days ago"},
       {SECS(-(30 * DAY)), "1 month ago"},
       {SECS(30 * DAY), "in 1 month"},
       {SECS(-(59 * DAY)), "1 month ago"},
       {SECS(-(60 * DAY)), "2 months ago"},
       {SECS(-(359 * DAY)), "11 months ago"},
       {SECS(-(360 * DAY)), "11 months ago"},
       {SECS(364 * DAY + 86399), "in 11 months"},
       {SECS(-(365 * DAY)), "1 year ago"},
       {SECS(365 * DAY), "in 1 year"},
       {SECS(-(729 * DAY)), "1 year ago"},
       {SECS(730 * DAY), "in 2 years"},
       {INT64_MIN, "292 years ago"},
       {INT64_MAX, "in 292 years"},
   };
   for (usize i = 0; i < ARRAY_SIZE(cases); i++)
      CHECK_STR(humanize_relative_time(&a, (duration){cases[i].ns}),
                cases[i].want);
}

static void test_integers(void) {
   CHECK_STR(humanize_grouped_u64(&a, 0), "0");
   CHECK_STR(humanize_grouped_u64(&a, 7), "7");
   CHECK_STR(humanize_grouped_u64(&a, 999), "999");
   CHECK_STR(humanize_grouped_u64(&a, 1000), "1,000");
   CHECK_STR(humanize_grouped_u64(&a, 12345), "12,345");
   CHECK_STR(humanize_grouped_u64(&a, 123456), "123,456");
   CHECK_STR(humanize_grouped_u64(&a, 1000000), "1,000,000");
   CHECK_STR(humanize_grouped_u64(&a, 999999999999999999),
             "999,999,999,999,999,999");
   CHECK_STR(humanize_grouped_u64(&a, 1000000000000000000u),
             "1,000,000,000,000,000,000");
   CHECK_STR(humanize_grouped_u64(&a, UINT64_MAX),
             "18,446,744,073,709,551,615");
   CHECK_STR(humanize_grouped_i64(&a, 0), "0");
   CHECK_STR(humanize_grouped_i64(&a, -1), "-1");
   CHECK_STR(humanize_grouped_i64(&a, -999), "-999");
   CHECK_STR(humanize_grouped_i64(&a, -1000), "-1,000");
   CHECK_STR(humanize_grouped_i64(&a, 1234567), "1,234,567");
   CHECK_STR(humanize_grouped_i64(&a, -1234567), "-1,234,567");
   CHECK_STR(humanize_grouped_i64(&a, INT64_MAX), "9,223,372,036,854,775,807");
   CHECK_STR(humanize_grouped_i64(&a, INT64_MIN), "-9,223,372,036,854,775,808");
   CHECK_STR(humanize_compact_u64(&a, 0), "0");
   CHECK_STR(humanize_compact_u64(&a, 999), "999");
   CHECK_STR(humanize_compact_u64(&a, 1000), "1K");
   CHECK_STR(humanize_compact_u64(&a, 1004), "1K");
   CHECK_STR(humanize_compact_u64(&a, 1005), "1.01K");
   CHECK_STR(humanize_compact_u64(&a, 1050), "1.05K");
   CHECK_STR(humanize_compact_u64(&a, 1100), "1.1K");
   CHECK_STR(humanize_compact_u64(&a, 1500), "1.5K");
   CHECK_STR(humanize_compact_u64(&a, 10049), "10K");
   CHECK_STR(humanize_compact_u64(&a, 10050), "10.1K");
   CHECK_STR(humanize_compact_u64(&a, 90800), "90.8K");
   CHECK_STR(humanize_compact_u64(&a, 123400), "123K");
   CHECK_STR(humanize_compact_u64(&a, 123500), "124K");
   CHECK_STR(humanize_compact_u64(&a, 1570000), "1.57M");
   CHECK_STR(humanize_compact_u64(&a, 2050000000), "2.05B");
   CHECK_STR(humanize_compact_u64(&a, 3400000000000), "3.4T");
   CHECK_STR(humanize_compact_u64(&a, 9994), "9.99K");
   CHECK_STR(humanize_compact_u64(&a, 9995), "10K");
   CHECK_STR(humanize_compact_u64(&a, 99949), "99.9K");
   CHECK_STR(humanize_compact_u64(&a, 99950), "100K");
   CHECK_STR(humanize_compact_u64(&a, 999499), "999K");
   CHECK_STR(humanize_compact_u64(&a, 999500), "1M");
   CHECK_STR(humanize_compact_u64(&a, 999499999), "999M");
   CHECK_STR(humanize_compact_u64(&a, 999500000), "1B");
   CHECK_STR(humanize_compact_u64(&a, 999499999999), "999B");
   CHECK_STR(humanize_compact_u64(&a, 999500000000), "1T");
   CHECK_STR(humanize_compact_u64(&a, 9995000000000), "10T");
   CHECK_STR(humanize_compact_u64(&a, 99950000000000), "100T");
   CHECK_STR(humanize_compact_u64(&a, 999499999999999), "999T");
   CHECK_STR(humanize_compact_u64(&a, 999500000000000), "1000T");
   CHECK_STR(humanize_compact_u64(&a, 1000000000000000), "1000T");
   CHECK_STR(humanize_compact_u64(&a, 18446743499999999999u), "18446743T");
   CHECK_STR(humanize_compact_u64(&a, 18446743500000000000u), "18446744T");
   CHECK_STR(humanize_compact_u64(&a, UINT64_MAX), "18446744T");
   CHECK_STR(humanize_compact_i64(&a, 0), "0");
   CHECK_STR(humanize_compact_i64(&a, -1), "-1");
   CHECK_STR(humanize_compact_i64(&a, -999), "-999");
   CHECK_STR(humanize_compact_i64(&a, -1500), "-1.5K");
   CHECK_STR(humanize_compact_i64(&a, -9995), "-10K");
   CHECK_STR(humanize_compact_i64(&a, -999500), "-1M");
   CHECK_STR(humanize_compact_i64(&a, INT64_MAX), "9223372T");
   CHECK_STR(humanize_compact_i64(&a, INT64_MIN), "-9223372T");
}

static void test_floats(void) {
   CHECK_STR(humanize_compact_f64(&a, NAN), "NaN");
   CHECK_STR(humanize_compact_f64(&a, -NAN), "NaN");
   CHECK_STR(humanize_compact_f64(&a, INFINITY), "inf");
   CHECK_STR(humanize_compact_f64(&a, -INFINITY), "-inf");
   CHECK_STR(humanize_compact_f64(&a, 0.0), "0");
   CHECK_STR(humanize_compact_f64(&a, -0.0), "0");
   CHECK_STR(humanize_compact_f64(&a, -0.004), "0");
   CHECK_STR(humanize_compact_f64(&a, -DBL_MIN), "0");
   CHECK_STR(humanize_compact_f64(&a, -DBL_TRUE_MIN), "0");
   CHECK_STR(humanize_compact_f64(&a, 0.005), "0.01");
   CHECK_STR(humanize_compact_f64(&a, -0.005), "-0.01");
   CHECK_STR(humanize_compact_f64(&a, 0.125), "0.13");
   CHECK_STR(humanize_compact_f64(&a, 1.0), "1");
   CHECK_STR(humanize_compact_f64(&a, 1.2), "1.2");
   CHECK_STR(humanize_compact_f64(&a, -3.456), "-3.46");
   CHECK_STR(humanize_compact_f64(&a, 9.995), "9.99");
   CHECK_STR(humanize_compact_f64(&a, nextafter(9.995, INFINITY)), "10");
   CHECK_STR(humanize_compact_f64(&a, 9.996), "10");
   CHECK_STR(humanize_compact_f64(&a, 12.34), "12.3");
   CHECK_STR(humanize_compact_f64(&a, nextafter(99.95, 0)), "99.9");
   CHECK_STR(humanize_compact_f64(&a, 99.95), "100");
   CHECK_STR(humanize_compact_f64(&a, 123.5), "124");
   CHECK_STR(humanize_compact_f64(&a, nextafter(999.5, 0)), "999");
   CHECK_STR(humanize_compact_f64(&a, 999.5), "1K");
   CHECK_STR(humanize_compact_f64(&a, -999.5), "-1K");
   CHECK_STR(humanize_compact_f64(&a, nextafter(1000.0, 0)), "1K");
   CHECK_STR(humanize_compact_f64(&a, 1004.9999), "1K");
   CHECK_STR(humanize_compact_f64(&a, 1005.0), "1.01K");
   CHECK_STR(humanize_compact_f64(&a, 1500.0), "1.5K");
   CHECK_STR(humanize_compact_f64(&a, 9994.9999), "9.99K");
   CHECK_STR(humanize_compact_f64(&a, 9995.0), "10K");
   CHECK_STR(humanize_compact_f64(&a, -9995.0), "-10K");
   CHECK_STR(humanize_compact_f64(&a, 99950.0), "100K");
   CHECK_STR(humanize_compact_f64(&a, 999500.0), "1M");
   CHECK_STR(humanize_compact_f64(&a, 999500000.0), "1B");
   CHECK_STR(humanize_compact_f64(&a, 999500000000.0), "1T");
   CHECK_STR(humanize_compact_f64(&a, 1e15), "1000T");
   CHECK_STR(humanize_compact_f64(&a, nextafter(999999500000000000.0, 0)),
             "999999T");
   CHECK_STR(humanize_compact_f64(&a, 999999500000000000.0), "1.00e+18");
   CHECK_STR(humanize_compact_f64(&a, -999999500000000000.0), "-1.00e+18");
   CHECK_STR(humanize_compact_f64(&a, nextafter(1e18, 0)), "1.00e+18");
   CHECK_STR(humanize_compact_f64(&a, 1e18), "1.00e+18");
   CHECK_STR(humanize_compact_f64(&a, -1e18), "-1.00e+18");
   CHECK_STR(humanize_compact_f64(&a, 1.234e21), "1.23e+21");
   CHECK_STR(humanize_compact_f64(&a, DBL_MAX), "1.80e+308");
   CHECK_STR(humanize_compact_f64(&a, -DBL_MAX), "-1.80e+308");
}

#define PCT(v, decimals, plus, unicode_minus)                                  \
   humanize_percent_with(                                                      \
       &a, v, (humanize_percent_opts){decimals, plus, unicode_minus})

static void test_percent(void) {
   CHECK_STR(humanize_percent(&a, 3.6, 1), "3.6%");
   CHECK_STR(humanize_percent(&a, -3.6, 1), "-3.6%");
   CHECK_STR(humanize_percent(&a, 12.25, 1), "12.3%");
   CHECK_STR(humanize_percent(&a, 12.5, 0), "13%");
   CHECK_STR(PCT(3.6, 1, true, false), "+3.6%");
   CHECK_STR(PCT(-3.6, 1, true, false), "-3.6%");
   CHECK_STR(PCT(-3.6, 1, false, true), "−3.6%");
   CHECK_STR(PCT(-3.6, 2, true, true), "−3.60%");
   CHECK_STR(humanize_percent(&a, 1.5, 18), "1.500000000000000000%");
   CHECK_STR(humanize_percent(&a, 1.5, 19), "1.500000000000000000%");
   CHECK_STR(humanize_percent(&a, 1.5, 255), "1.500000000000000000%");
   CHECK_STR(PCT(-12.5, 18, false, true), "−12.500000000000000000%");
   CHECK_STR(humanize_percent(&a, 0.0, 1), "0.0%");
   CHECK_STR(humanize_percent(&a, -0.0, 1), "0.0%");
   CHECK_STR(PCT(0.0, 1, true, true), "0.0%");
   CHECK_STR(PCT(-0.0, 1, true, true), "0.0%");
   CHECK_STR(humanize_percent(&a, -0.01, 1), "0.0%");
   CHECK_STR(PCT(-0.01, 1, true, true), "0.0%");
   CHECK_STR(PCT(0.01, 1, true, true), "0.0%");
   CHECK_STR(PCT(-0.4, 0, true, true), "0%");
   CHECK_STR(PCT(-0.05, 1, true, true), "−0.1%");
   CHECK_STR(humanize_percent(&a, NAN, 1), "NaN");
   CHECK_STR(PCT(NAN, 1, true, true), "NaN");
   CHECK_STR(PCT(-NAN, 1, true, true), "NaN");
   CHECK_STR(humanize_percent(&a, INFINITY, 1), "inf");
   CHECK_STR(PCT(INFINITY, 1, true, false), "+inf");
   CHECK_STR(PCT(INFINITY, 1, false, true), "inf");
   CHECK_STR(humanize_percent(&a, -INFINITY, 1), "-inf");
   CHECK_STR(PCT(-INFINITY, 1, true, false), "-inf");
   CHECK_STR(PCT(-INFINITY, 1, false, true), "−inf");
   CHECK_STR(PCT(-INFINITY, 1, true, true), "−inf");
   CHECK_STR(humanize_percent(&a, 99.95, 1), "100.0%"); // just above the tie
   CHECK_STR(humanize_percent(&a, 2.5, -3), "3%");
   CHECK(humanize_percent(&a, DBL_MAX, 18).len == 309 + 1 + 18 + 1);
}

int main(void) {
   // Output must not depend on the locale; try one with a decimal comma.
   if (!setlocale(LC_ALL, "de_DE.UTF-8"))
      setlocale(LC_ALL, "");
   test_dates();
   test_relative_time();
   test_integers();
   test_floats();
   test_percent();
   arena_release(&a);
   return test_report("humanize_test");
}
