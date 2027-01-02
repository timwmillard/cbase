/* humanize.h — short English text for dates, relative times, numbers and
 * percentages: "5 minutes ago", "Dec 20-26", "1,234,567", "1.57M", "3.6%".
 * A port of Blood's humanize package.
 *
 * Single-header, same pattern as base.h. Needs datetime.h and base.h. In
 * exactly ONE translation unit:
 *
 *     #define BASE_IMPLEMENTATION
 *     #define DATETIME_IMPLEMENTATION
 *     #define HUMANIZE_IMPLEMENTATION
 *     #include "humanize.h"
 *
 * Usage:
 *
 *     duration ago = timestamp_between(timestamp_now(), created_at);
 *     string when = humanize_relative_time(&a, ago);      // "3 minutes ago"
 *     string n = humanize_compact_u64(&a, 1570000);       // "1.57M"
 *
 * Results live in the arena or are constants. Output doesn't depend on the C
 * locale. Every input is fine, including INT64_MIN and NaN.
 */

// >>header
#ifndef HUMANIZE_H
#define HUMANIZE_H

#ifndef DATETIME_H
#include "datetime.h"
#endif

// ---------------------------------------------------------------------------
// Dates and relative time
// ---------------------------------------------------------------------------

string humanize_date(arena *a, date d); // "Dec 5"

// "Dec 20", "Dec 20-26", "Nov 29-Dec 4" or "Dec 29, 2026-Jan 4, 2027". `sep`
// goes in as is, e.g. S("-") or S(" - "). The two dates may be in any order.
string humanize_date_range(arena *a, date start, date end, string sep);

// "5 minutes ago" when negative, "in 2 days" when positive, "just now" under
// a minute either way. Rounds down. A month is 30 days and a year 365.
string humanize_relative_time(arena *a, duration delta);

// One letter, for calendar headings: "M", "J". Empty if out of range.
string humanize_weekday_narrow(weekday w);
string humanize_month_narrow(int month); // 1..12

// ---------------------------------------------------------------------------
// Numbers
// ---------------------------------------------------------------------------
// All rounding is half away from zero, on the exact value.

string humanize_grouped_u64(arena *a, u64 n); // "1,234,567"
string humanize_grouped_i64(arena *a, i64 n);

// Three significant digits and K, M, B or T: "999", "1.01K", "12.3M". From
// 1000T up, whole trillions.
string humanize_compact_u64(arena *a, u64 n);
string humanize_compact_i64(arena *a, i64 n);
// The same, and below 1000: "0.13", "12.3", "124". From about 1e18, "1.23e+21".
string humanize_compact_f64(arena *a, f64 x);

typedef struct {
   int decimals;       // clamped to 0..18
   bool plus;          // write '+' on positive values
   bool unicode_minus; // U+2212 rather than '-'
} humanize_percent_opts;

// `value` is already in percent: 3.6 with 1 decimal is "3.6%". Values that
// round to zero have no sign. NaN and infinities have no '%'.
string humanize_percent(arena *a, f64 value, int decimals);
string humanize_percent_with(arena *a, f64 value, humanize_percent_opts opts);

#endif // HUMANIZE_H

// >>implementation
#if defined(HUMANIZE_IMPLEMENTATION) && !defined(HUMANIZE_IMPLEMENTED)
#define HUMANIZE_IMPLEMENTED

#include <math.h>
#include <stdio.h>
#include <string.h>

static u64 hm_abs(i64 n) {
   return n < 0 ? 0 - (u64)n : (u64)n;
}

// Dates and relative time

static void hm_write_date(string_builder *sb, date d, bool with_year) {
   sb_append(sb, month_short(d.month));
   sb_appendf(sb, " %d", d.day);
   if (with_year)
      sb_appendf(sb, ", %ld", (long)d.year);
}

string humanize_date(arena *a, date d) {
   string_builder sb = sb_init(a);
   hm_write_date(&sb, d, false);
   return sb_string(&sb);
}

string humanize_date_range(arena *a, date start, date end, string sep) {
   int order = date_cmp(start, end);
   if (order == 0)
      return humanize_date(a, start);
   if (order > 0) {
      date t = start;
      start = end;
      end = t;
   }
   bool years = start.year != end.year;
   string_builder sb = sb_init(a);
   hm_write_date(&sb, start, years);
   sb_append(&sb, sep);
   if (!years && start.month == end.month)
      sb_appendf(&sb, "%d", end.day);
   else
      hm_write_date(&sb, end, years);
   return sb_string(&sb);
}

string humanize_relative_time(arena *a, duration delta) {
   u64 secs = hm_abs(delta.ns) / 1000000000;
   u64 days = secs / 86400;
   u64 n;
   const char *unit;
   if (secs < 60) {
      return S("just now");
   } else if (secs < 3600) {
      n = secs / 60;
      unit = "minute";
   } else if (days < 1) {
      n = secs / 3600;
      unit = "hour";
   } else if (days < 30) {
      n = days;
      unit = "day";
   } else if (days < 365) {
      n = days < 360 ? days / 30 : 11; // never "12 months"
      unit = "month";
   } else {
      n = days / 365;
      unit = "year";
   }
   return stringf(a, "%s%llu %s%s%s", delta.ns > 0 ? "in " : "",
                  (unsigned long long)n, unit, n == 1 ? "" : "s",
                  delta.ns < 0 ? " ago" : "");
}

string humanize_weekday_narrow(weekday w) {
   return string_prefix(weekday_short(w), 1);
}

string humanize_month_narrow(int month) {
   return string_prefix(month_short(month), 1);
}

// Integers

static string hm_grouped(arena *a, bool neg, u64 n) {
   char digits[24];
   int len = snprintf(digits, sizeof(digits), "%llu", (unsigned long long)n);
   string_builder sb = sb_init(a);
   if (neg)
      sb_push(&sb, '-');
   for (int i = 0; i < len; i++) {
      if (i > 0 && (len - i) % 3 == 0)
         sb_push(&sb, ',');
      sb_push(&sb, digits[i]);
   }
   return sb_string(&sb);
}

string humanize_grouped_u64(arena *a, u64 n) {
   return hm_grouped(a, false, n);
}

string humanize_grouped_i64(arena *a, i64 n) {
   return hm_grouped(a, n < 0, hm_abs(n));
}

static string hm_compact(arena *a, bool neg, u64 n) {
   const char *sign = neg ? "-" : "";
   if (n < 1000)
      return stringf(a, "%s%d", sign, (int)n);

   static const char units[] = "KMBT";
   int unit = 0;
   u64 scale = 1000;
   while (unit < 3 && n >= scale * 1000) {
      scale *= 1000;
      unit++;
   }

   int decimals = n < scale * 10 ? 2 : n < scale * 100 ? 1 : 0;
   u64 parts = decimals == 2 ? 100 : decimals == 1 ? 10 : 1; // per unit
   u64 step = scale / parts;
   u64 v = n / step + (n % step >= step / 2);
   if (v == 1000 && decimals == 0 && unit < 3) { // 999.5K is 1M
      v = 1;
      unit++;
   }

   u64 whole = v / parts;
   u64 frac = v % parts;
   for (; decimals > 0 && frac % 10 == 0; frac /= 10)
      decimals--;
   if (decimals == 0)
      return stringf(a, "%s%llu%c", sign, (unsigned long long)whole,
                     units[unit]);
   return stringf(a, "%s%llu.%0*d%c", sign, (unsigned long long)whole, decimals,
                  (int)frac, units[unit]);
}

string humanize_compact_u64(arena *a, u64 n) {
   return hm_compact(a, false, n);
}

string humanize_compact_i64(arena *a, i64 n) {
   return hm_compact(a, n < 0, hm_abs(n));
}

// Floating point. printf rounds exact ties to even ("%.1f" of 12.25 is
// "12.2"), so print every digit, which for a f64 is at most 309 before the
// point and 1074 after it, and round those.

#define HM_FRAC_DIGITS 1074

typedef struct {
   char digits[1400]; // no decimal point
   int whole;         // how many of them are before the point
} hm_decimal;

// For finite x >= 0.
static void hm_expand(hm_decimal *d, f64 x) {
   char buf[1400];
   int len = snprintf(buf, sizeof(buf), "%.*f", HM_FRAC_DIGITS, x);
   int n = 0;
   d->digits[n++] = '0'; // room for a carry
   for (int i = 0; i < len; i++)
      if (buf[i] >= '0' && buf[i] <= '9') // the point depends on the locale
         d->digits[n++] = buf[i];
   d->whole = n - HM_FRAC_DIGITS;
}

// Round to the first `keep` digits.
static void hm_round(hm_decimal *d, int keep) {
   if (d->digits[keep] < '5')
      return;
   int i = keep - 1;
   for (; d->digits[i] == '9'; i--)
      d->digits[i] = '0';
   d->digits[i]++;
}

// Writes finite x >= 0 with exactly `decimals` decimals.
static void hm_write_fixed(string_builder *sb, f64 x, int decimals) {
   hm_decimal d;
   hm_expand(&d, x);
   hm_round(&d, d.whole + decimals);
   int start = d.digits[0] == '0'; // skip the carry digit if unused
   sb_append_from_bytes(sb, d.digits + start, (usize)(d.whole - start));
   if (decimals > 0) {
      sb_push(sb, '.');
      sb_append_from_bytes(sb, d.digits + d.whole, (usize)decimals);
   }
}

// x >= 1, as "1.23e+21".
static string hm_scientific(arena *a, bool neg, f64 x) {
   hm_decimal d;
   hm_expand(&d, x);
   hm_round(&d, 4); // the carry digit, then three
   int start = d.digits[0] == '0';
   const char *p = d.digits + start;
   return stringf(a, "%s%c.%c%ce+%02d", neg ? "-" : "", p[0], p[1], p[2],
                  d.whole - start - 1);
}

string humanize_compact_f64(arena *a, f64 x) {
   if (isnan(x))
      return S("NaN");
   if (isinf(x))
      return x < 0 ? S("-inf") : S("inf");

   bool neg = x < 0;
   f64 mag = fabs(x);
   if (mag >= 999999500000000000.0) // would round to 1000000T
      return hm_scientific(a, neg, mag);
   // From here up a fraction can't change the rounding, so drop it.
   if (mag >= 1000)
      return hm_compact(a, neg, (u64)mag);

   string_builder sb = sb_init(a);
   sb_push(&sb, '-');
   int decimals = mag < 10 ? 2 : mag < 100 ? 1 : 0;
   hm_write_fixed(&sb, mag, decimals);
   string s = sb_string(&sb);
   if (decimals > 0) {
      while (s.data[s.len - 1] == '0')
         s.len--;
      s = string_trim_suffix(s, S("."));
   }
   if (string_eq(s, S("-0")))
      return S("0");
   if (string_eq(s, S("-1000")))
      return neg ? S("-1K") : S("1K");
   return neg ? s : string_trim_prefix(s, S("-"));
}

string humanize_percent(arena *a, f64 value, int decimals) {
   return humanize_percent_with(a, value,
                                (humanize_percent_opts){.decimals = decimals});
}

string humanize_percent_with(arena *a, f64 value, humanize_percent_opts opts) {
   if (isnan(value))
      return S("NaN");

   string sign = {0};
   if (value < 0)
      sign = opts.unicode_minus ? S("\xE2\x88\x92") : S("-");
   else if (opts.plus)
      sign = S("+");
   if (isinf(value))
      return string_concat(a, sign, S("inf"));

   int decimals = opts.decimals < 0    ? 0
                  : opts.decimals > 18 ? 18
                                       : opts.decimals;
   string_builder sb = sb_init(a);
   sb_append(&sb, sign);
   hm_write_fixed(&sb, fabs(value), decimals);
   sb_push(&sb, '%');
   string s = sb_string(&sb);
   if (string_index_of_any(s, S("123456789")) < 0)
      s = string_trim_prefix(s, sign);
   return s;
}

#endif // HUMANIZE_IMPLEMENTATION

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
