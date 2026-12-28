#include "ops.h"

#include <string.h>

const char *const GROUP_NAME[GROUP_COUNT] = {
    "Slice", "Search", "Split", "Transform", "Parse", "UTF-8", "Build",
};

// clang-format off
const op_info OP_INFO[OP_COUNT] = {
    [OP_SLICE]       = {.name = "string_slice", .group = GROUP_SLICE, .n_label = "start", .n2_label = "end", .n_default = 2, .n2_default = -2, .n_signed = true, .returns = "string", .chain = true},
    [OP_PREFIX]      = {.name = "string_prefix", .group = GROUP_SLICE, .n_label = "n", .n_default = 5, .returns = "string", .chain = true},
    [OP_SUFFIX]      = {.name = "string_suffix", .group = GROUP_SLICE, .n_label = "n", .n_default = 10, .returns = "string", .chain = true},
    [OP_TRIM]        = {.name = "string_trim", .group = GROUP_SLICE, .returns = "string", .chain = true},
    [OP_TRIM_LEFT]   = {.name = "string_trim_left", .group = GROUP_SLICE, .returns = "string", .chain = true},
    [OP_TRIM_RIGHT]  = {.name = "string_trim_right", .group = GROUP_SLICE, .returns = "string", .chain = true},
    [OP_TRIM_PREFIX] = {.name = "string_trim_prefix", .group = GROUP_SLICE, .text_label = "prefix", .text_default = "  GET ", .returns = "string", .chain = true},
    [OP_TRIM_SUFFIX] = {.name = "string_trim_suffix", .group = GROUP_SLICE, .text_label = "suffix", .text_default = "HTTP/1.1  ", .returns = "string", .chain = true},
    [OP_INDEX_OF]    = {.name = "string_index_of", .group = GROUP_SEARCH, .text_label = "needle", .text_default = "html", .returns = "isize", .chain = false},
    [OP_LAST_INDEX_OF] = {.name = "string_last_index_of", .group = GROUP_SEARCH, .text_label = "needle", .text_default = "/", .returns = "isize", .chain = false},
    [OP_INDEX_OF_CHAR] = {.name = "string_index_of_char", .group = GROUP_SEARCH, .text_label = "char (first byte)", .text_default = "?", .returns = "isize", .chain = false},
    [OP_INDEX_OF_ANY]  = {.name = "string_index_of_any", .group = GROUP_SEARCH, .text_label = "any of", .text_default = "?=&", .returns = "isize", .chain = false},
    [OP_CONTAINS]    = {.name = "string_contains", .group = GROUP_SEARCH, .text_label = "needle", .text_default = "lang", .returns = "bool", .chain = false},
    [OP_STARTS_WITH] = {.name = "string_starts_with", .group = GROUP_SEARCH, .text_label = "prefix", .text_default = "GET", .returns = "bool", .chain = false},
    [OP_ENDS_WITH]   = {.name = "string_ends_with", .group = GROUP_SEARCH, .text_label = "suffix", .text_default = "1.1  ", .returns = "bool", .chain = false},
    [OP_EQ_NOCASE]   = {.name = "string_eq_nocase", .group = GROUP_SEARCH, .text_label = "other", .text_default = "  get /INDEX.html?lang=en http/1.1  ", .returns = "bool", .chain = false},
    [OP_CMP]         = {.name = "string_cmp", .group = GROUP_SEARCH, .text_label = "other", .text_default = "  GET /index.html?lang=fr HTTP/1.1  ", .returns = "int", .chain = false},
    [OP_CUT]         = {.name = "string_cut", .group = GROUP_SPLIT, .text_label = "sep", .text_default = "?", .returns = "bool, two strings", .chain = false},
    [OP_EACH_SPLIT]  = {.name = "string_each_split", .group = GROUP_SPLIT, .text_label = "sep", .text_default = " ", .returns = "a loop of tokens", .chain = false},
    [OP_SPLIT]       = {.name = "string_split", .group = GROUP_SPLIT, .text_label = "delim", .text_default = "/", .returns = "string_array", .chain = false},
    [OP_UPPER]       = {.name = "string_upper", .group = GROUP_TRANSFORM, .returns = "string", .chain = true},
    [OP_LOWER]       = {.name = "string_lower", .group = GROUP_TRANSFORM, .returns = "string", .chain = true},
    [OP_CONCAT]      = {.name = "string_concat", .group = GROUP_TRANSFORM, .text_label = "tail", .text_default = "#top", .returns = "string", .chain = true},
    [OP_REPLACE]     = {.name = "string_replace", .group = GROUP_TRANSFORM, .text_label = "from", .text2_label = "to", .text_default = "en", .text2_default = "pt-BR", .returns = "string", .chain = true},
    [OP_DUP]         = {.name = "string_dup", .group = GROUP_TRANSFORM, .returns = "string", .chain = true},
    [OP_CSTR]        = {.name = "string_cstr", .group = GROUP_TRANSFORM, .returns = "const char *", .chain = false},
    [OP_TO_I64]      = {.name = "string_to_i64", .group = GROUP_PARSE, .returns = "bool, i64", .chain = false},
    [OP_TO_U64]      = {.name = "string_to_u64", .group = GROUP_PARSE, .returns = "bool, u64", .chain = false},
    [OP_TO_F64]      = {.name = "string_to_f64", .group = GROUP_PARSE, .returns = "bool, f64", .chain = false},
    [OP_RUNES]       = {.name = "string_each_rune", .group = GROUP_UTF8, .returns = "a loop of runes", .chain = false},
    [OP_UTF8_PREFIX] = {.name = "string_utf8_prefix", .group = GROUP_UTF8, .n_label = "runes", .n_default = 3, .returns = "string", .chain = true},
    [OP_BUILDER]     = {.name = "sb_append", .group = GROUP_BUILD, .text_label = "separator", .n_label = "words", .text_default = ", ", .n_default = 99, .returns = "string", .chain = true},
};
// clang-format on

// `x` as a C string literal, so calls and values read like the code.
static string quoted(arena *a, string x) {
   string_builder sb = sb_init(a);
   sb_push(&sb, '"');
   for (usize i = 0; i < x.len; i++) {
      u8 c = (u8)x.data[i];
      if (c == '"' || c == '\\')
         sb_appendf(&sb, "\\%c", c);
      else if (c == '\n')
         sb_append(&sb, S("\\n"));
      else if (c == '\r')
         sb_append(&sb, S("\\r"));
      else if (c == '\t')
         sb_append(&sb, S("\\t"));
      else if (c == 0)
         sb_append(&sb, S("\\0"));
      else if (c < 32 || c == 127)
         sb_appendf(&sb, "\\x%02x", c);
      else
         sb_push(&sb, (char)c);
   }
   sb_push(&sb, '"');
   const char *z = sb_cstr(&sb);
   return (string){z, sb.len};
}

static void add_value(op_result *r, string label, string x) {
   named_list_push(&r->values, (named){label, x});
}

static void add_block(op_result *r, const void *p, usize len, usize extra,
                      string label) {
   buffer_list_push(
       &r->buffers,
       (buffer){.data = p, .len = len, .extra = extra, .label = label});
}

static void slice_result(arena *a, op_result *r, string x) {
   r->out = x;
   r->value = stringf(a, STR_FMT "  (len %zu)", STR_ARG(quoted(a, x)), x.len);
   add_value(r, S("result"), x);
}

// A transform's result: a new block in the arena, NUL-terminated past len.
static void copy_result(arena *a, op_result *r, string x, const char *what) {
   r->out = x;
   r->value = stringf(a, STR_FMT "  (len %zu)", STR_ARG(quoted(a, x)), x.len);
   add_value(r, S("result"), x);
   add_block(r, x.data, x.len, 1,
             stringf(a, "%s: %zu bytes + NUL", what, x.len));
}

static void index_result(arena *a, op_result *r, isize i, usize len) {
   r->value = stringf(a, "%td", i);
   r->failed = i < 0;
   if (i >= 0)
      span_list_push(&r->spans, (span){(usize)i, len, S("match")});
}

static void bool_result(op_result *r, bool b) {
   r->value = b ? S("true") : S("false");
   r->failed = !b;
}

static void append_tracked(arena *a, op_result *r, string_builder *sb,
                           string piece, int *allocs) {
   const char *before = sb->data;
   usize len = sb->len, cap = sb->cap;
   sb_append(sb, piece);
   if (sb->data == before)
      return;
   (*allocs)++;
   if (before) {
      add_block(r, before, len, cap - len,
                stringf(a, "old sb buffer, cap %zu: left behind", cap));
      r->buffers.items[r->buffers.len - 1].stale = true;
   }
}

static void run_builder(arena *data, arena *a, op_result *r, op_args in) {
   string_builder sb = sb_init(data);
   int words = 0, allocs = 0;
   string_each_split(word, S(" "), in.s) {
      if (word.len == 0)
         continue;
      if (words == in.n)
         break;
      if (words > 0)
         append_tracked(a, r, &sb, in.text, &allocs);
      append_tracked(a, r, &sb, word, &allocs);
      words++;
   }
   if (sb.data)
      add_block(r, sb.data, sb.len, sb.cap - sb.len,
                stringf(a, "sb.data: len %zu, cap %zu", sb.len, sb.cap));
   r->out = sb_string(&sb);
   add_value(r, S("result"), r->out);
   r->call = stringf(a,
                     "string_builder sb = sb_init(&a);\n"
                     "string_each_split(w, S(\" \"), s)  // %d words\n"
                     "   sb_append(&sb, sep), sb_append(&sb, w);  "
                     "// sep between words\n"
                     "string result = sb_string(&sb);",
                     words);
   r->value =
       stringf(a, "len %zu, cap %zu, %d allocations", sb.len, sb.cap, allocs);
   r->note = S("The first append reserves 16 bytes. When the next one does "
               "not fit, capacity doubles and arena_realloc copies the bytes "
               "to a new buffer. The old buffers stay in the arena until it "
               "is reset; doubling keeps that waste bounded. sb_string is a "
               "view of the live buffer, so the next append can move it.");
}

static bool ident_char(char c) {
   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_';
}

// Renames the identifiers `s` and `result` in C or prose, so a step in a
// chain reads `string r2 = string_upper(&a, r1);`. Text inside quotes is
// left alone (a needle may be "s"), and so is an `s` after an apostrophe.
static string rename_idents(arena *a, string text, string in, string out,
                            bool result_too) {
   string_builder sb = sb_init(a);
   char quote = 0;
   for (usize i = 0; i < text.len;) {
      char c = text.data[i];
      if (quote) {
         sb_push(&sb, c);
         if (c == '\\' && i + 1 < text.len)
            sb_push(&sb, text.data[++i]);
         else if (c == quote)
            quote = 0;
         i++;
         continue;
      }
      if (c == '"') {
         quote = c;
         sb_push(&sb, c);
         i++;
         continue;
      }
      usize j = i;
      while (j < text.len && ident_char(text.data[j]))
         j++;
      if (j == i) {
         sb_push(&sb, c);
         i++;
         continue;
      }
      string word = {text.data + i, j - i};
      bool after_apostrophe = i > 0 && text.data[i - 1] == '\'';
      if (string_eq(word, S("s")) && !after_apostrophe)
         sb_append(&sb, in);
      else if (result_too && string_eq(word, S("result")))
         sb_append(&sb, out);
      else
         sb_append(&sb, word);
      i = j;
   }
   const char *z = sb_cstr(&sb);
   return (string){z, sb.len};
}

op_result op_run(arena *data, arena *a, op_kind op, op_args in) {
   op_result r = {.values = named_list_init(a),
                  .spans = span_list_init(a),
                  .buffers = buffer_list_init(a),
                  .runes = rune_list_init(a)};
   string s = in.s, t = in.text, t2 = in.text2;
   string qt = quoted(a, t), qt2 = quoted(a, t2);
   const char *name = OP_INFO[op].name;
   switch (op) {
   case OP_SLICE:
      r.call =
          stringf(a, "string result = string_slice(s, %td, %td);", in.n, in.n2);
      slice_result(a, &r, string_slice(s, in.n, in.n2));
      r.note = S("Negative indices count from the end and out of range ones "
                 "clamp. The result is a new struct pointing into the same "
                 "bytes as s: nothing is copied.");
      break;
   case OP_PREFIX:
   case OP_SUFFIX: {
      usize n = in.n < 0 ? 0 : (usize)in.n;
      r.call = stringf(a, "string result = %s(s, %zu);", name, n);
      slice_result(a, &r,
                   op == OP_PREFIX ? string_prefix(s, n) : string_suffix(s, n));
      r.note = S("n clamps to s.len. The result is a slice of s, so it lives "
                 "wherever s lives.");
      break;
   }
   case OP_TRIM:
   case OP_TRIM_LEFT:
   case OP_TRIM_RIGHT: {
      string x = op == OP_TRIM        ? string_trim(s)
                 : op == OP_TRIM_LEFT ? string_trim_left(s)
                                      : string_trim_right(s);
      r.call = stringf(a, "string result = %s(s);", name);
      slice_result(a, &r, x);
      r.note = S("Trimming moves data forward and shortens len past "
                 "isspace() bytes. Nothing is copied or written.");
      break;
   }
   case OP_TRIM_PREFIX:
   case OP_TRIM_SUFFIX: {
      string x = op == OP_TRIM_PREFIX ? string_trim_prefix(s, t)
                                      : string_trim_suffix(s, t);
      r.call = stringf(a, "string result = %s(s, S(" STR_FMT "));", name,
                       STR_ARG(qt));
      slice_result(a, &r, x);
      r.note = S("Only an exact match is removed; otherwise s comes back as "
                 "it was.");
      break;
   }
   case OP_INDEX_OF:
   case OP_LAST_INDEX_OF:
      r.call = stringf(a, "%s(s, S(" STR_FMT "))", name, STR_ARG(qt));
      index_result(a, &r,
                   op == OP_INDEX_OF ? string_index_of(s, t)
                                     : string_last_index_of(s, t),
                   t.len);
      r.note = S("A byte offset into s, or -1. An empty needle matches at 0 "
                 "(index_of) or s.len (last_index_of).");
      break;
   case OP_INDEX_OF_CHAR: {
      char c = t.len ? t.data[0] : ' ';
      r.call = stringf(a, "string_index_of_char(s, '%c')", c);
      index_result(a, &r, string_index_of_char(s, c), 1);
      r.note = S("Like strchr, but bounded by len rather than a NUL.");
      break;
   }
   case OP_INDEX_OF_ANY:
      r.call =
          stringf(a, "string_index_of_any(s, S(" STR_FMT "))", STR_ARG(qt));
      index_result(a, &r, string_index_of_any(s, t), 1);
      r.note = S("The first byte of s that is any byte of the set, as a "
                 "strtok-style delimiter search.");
      break;
   case OP_CONTAINS:
      r.call = stringf(a, "string_contains(s, S(" STR_FMT "))", STR_ARG(qt));
      bool_result(&r, string_contains(s, t));
      if (!r.failed)
         span_list_push(&r.spans, (span){(usize)string_index_of(s, t), t.len,
                                         S("first match")});
      add_value(&r, S("needle"), t);
      r.note = S("true if string_index_of finds the needle.");
      break;
   case OP_STARTS_WITH:
   case OP_ENDS_WITH: {
      bool b = op == OP_STARTS_WITH ? string_starts_with(s, t)
                                    : string_ends_with(s, t);
      r.call = stringf(a, "%s(s, S(" STR_FMT "))", name, STR_ARG(qt));
      bool_result(&r, b);
      if (b)
         span_list_push(&r.spans,
                        (span){op == OP_STARTS_WITH ? 0 : s.len - t.len, t.len,
                               S("compared bytes")});
      add_value(&r, op == OP_STARTS_WITH ? S("prefix") : S("suffix"), t);
      r.note = S("Compares bytes; leading or trailing spaces count.");
      break;
   }
   case OP_EQ_NOCASE:
   case OP_CMP: {
      r.call = stringf(a, "%s(s, other)", name);
      if (op == OP_EQ_NOCASE) {
         bool_result(&r, string_eq_nocase(s, t));
      } else {
         int c = string_cmp(s, t);
         r.value = stringf(a, "%d%s", c,
                           c < 0   ? "  (s sorts first)"
                           : c > 0 ? "  (s sorts after)"
                                   : "  (equal)");
      }
      usize i = 0;
      while (i < s.len && i < t.len &&
             (op == OP_CMP ? s.data[i] == t.data[i]
                           : (s.data[i] | 32) == (t.data[i] | 32)))
         i++;
      if (i < s.len)
         span_list_push(&r.spans, (span){i, 1, S("first difference")});
      add_value(&r, S("other"), t);
      r.note = op == OP_CMP
                   ? S("memcmp order: the first differing byte decides, and "
                       "a prefix sorts before any longer string.")
                   : S("Folds ASCII letters only; utf8.h has Unicode "
                       "caseless comparison.");
      break;
   }
   case OP_CUT: {
      string before = {0}, after = {0};
      bool found = string_cut(s, t, &before, &after);
      r.call = stringf(a,
                       "string before, after;\n"
                       "string_cut(s, S(" STR_FMT "), &before, &after)",
                       STR_ARG(qt));
      r.value = stringf(a, "%s:  before " STR_FMT ", after " STR_FMT,
                        found ? "true" : "false", STR_ARG(quoted(a, before)),
                        STR_ARG(quoted(a, after)));
      r.failed = !found;
      add_value(&r, S("before"), before);
      add_value(&r, S("after"), after);
      if (found)
         span_list_push(&r.spans, (span){before.len, t.len, S("sep")});
      r.note = S("Go-style cut around the first separator. Both halves are "
                 "slices of s; the separator belongs to neither.");
      break;
   }
   case OP_EACH_SPLIT: {
      int n = 0;
      string_each_split(tok, t, s) {
         add_value(&r, stringf(a, "tok, pass %d", n), tok);
         n++;
      }
      r.call = stringf(a, "string_each_split(tok, S(" STR_FMT "), s) { ... }",
                       STR_ARG(qt));
      r.value = stringf(a, "%d tokens", n);
      r.note = S("No allocation: tok is one struct, reassigned each pass to "
                 "a new slice of s. n separators give n + 1 tokens, so "
                 "neighbouring separators give empty tokens.");
      break;
   }
   case OP_SPLIT: {
      string_array arr = string_split(data, s, t);
      for (usize i = 0; i < arr.len; i++)
         add_value(&r, stringf(a, "arr.items[%zu]", i), arr.items[i]);
      if (arr.len) {
         add_block(&r, arr.items, arr.len * sizeof(string), 0,
                   stringf(a, "arr.items: %zu x %zu B string structs", arr.len,
                           sizeof(string)));
         r.buffers.items[r.buffers.len - 1].structs = true;
      }
      r.call =
          stringf(a, "string_array arr = string_split(&a, s, S(" STR_FMT "));",
                  STR_ARG(qt));
      r.value = stringf(a, "string_array with %zu items", arr.len);
      r.note = S("The only allocation is the array of string structs. Their "
                 "data pointers, visible in the arena bytes, still point "
                 "into s; the text is not copied.");
      break;
   }
   case OP_UPPER:
   case OP_LOWER:
   case OP_DUP:
      r.call = stringf(a, "string result = %s(&a, s);", name);
      copy_result(a, &r,
                  op == OP_UPPER   ? string_upper(data, s)
                  : op == OP_LOWER ? string_lower(data, s)
                                   : string_dup(data, s),
                  name);
      r.note = S("A transform copies into the arena. The copy is "
                 "NUL-terminated, but the NUL is not counted in len.");
      break;
   case OP_CSTR: {
      const char *z = string_cstr(data, s);
      r.call = S("const char *z = string_cstr(&a, s);");
      copy_result(a, &r, string_view(z), "string_cstr");
      r.note = S("For APIs that need a char *: s itself may not end in a "
                 "NUL, so it is copied with one.");
      break;
   }
   case OP_CONCAT:
      r.call = stringf(a, "string result = string_concat(&a, s, tail);");
      add_value(&r, S("tail"), t);
      copy_result(a, &r, string_concat(data, s, t), "string_concat");
      r.note = S("One allocation of s.len + tail.len + 1, filled from both.");
      break;
   case OP_REPLACE:
      r.call = stringf(a,
                       "string result = string_replace(&a, s, S(" STR_FMT
                       "), S(" STR_FMT "));",
                       STR_ARG(qt), STR_ARG(qt2));
      copy_result(a, &r, string_replace(data, s, t, t2), "string_replace");
      r.note = S("Always a new string in the arena, even when nothing "
                 "matched.");
      break;
   case OP_TO_I64:
   case OP_TO_U64:
   case OP_TO_F64: {
      bool ok;
      if (op == OP_TO_I64) {
         i64 v = 0;
         ok = string_to_i64(s, &v);
         r.value = ok ? stringf(a, "true, out = %lld", (long long)v)
                      : S("false, out untouched");
      } else if (op == OP_TO_U64) {
         u64 v = 0;
         ok = string_to_u64(s, &v);
         r.value = ok ? stringf(a, "true, out = %llu", (unsigned long long)v)
                      : S("false, out untouched");
      } else {
         f64 v = 0;
         ok = string_to_f64(s, &v);
         r.value = ok ? stringf(a, "true, out = %.17g", v)
                      : S("false, out untouched");
      }
      r.call = stringf(a, "%s(s, &out)", name);
      r.failed = !ok;
      if (ok)
         span_list_push(&r.spans, (span){0, s.len, S("parsed")});
      r.note = S("Parses all of s in place, with no copy. Whitespace is a "
                 "failure: call string_trim first.");
      break;
   }
   case OP_RUNES: {
      string_each_rune(it, s) {
         rune_list_push(&r.runes, (rune_cell){it.pos, it.size, it.r});
      }
      r.call = S("string_each_rune(it, s) { it.r, it.pos, it.size }");
      r.value =
          stringf(a, "%zu runes in %zu bytes, %s", r.runes.len, s.len,
                  string_utf8_valid(s) ? "valid UTF-8" : "not valid UTF-8");
      r.note = S("Strict decoding: each ill-formed sequence becomes U+FFFD "
                 "and consumes the longest prefix that could have started a "
                 "valid one.");
      break;
   }
   case OP_UTF8_PREFIX: {
      usize n = in.n < 0 ? 0 : (usize)in.n;
      string_each_rune(it, s) {
         rune_list_push(&r.runes, (rune_cell){it.pos, it.size, it.r});
      }
      r.call = stringf(a, "string result = string_utf8_prefix(s, %zu);", n);
      slice_result(a, &r, string_utf8_prefix(s, n));
      r.note = S("The one rune-counted helper. It never splits a codepoint, "
                 "so the byte length depends on the text.");
      break;
   }
   case OP_BUILDER:
      run_builder(data, a, &r, in);
      break;
   case OP_COUNT:
      UNREACHABLE();
   }
   string in_name = in.in_name.len ? in.in_name : S("s");
   string out_name = in.out_name.len ? in.out_name : S("result");
   r.call = rename_idents(a, r.call, in_name, out_name, true);
   r.value = rename_idents(a, r.value, in_name, out_name, false);
   r.note = rename_idents(a, r.note, in_name, out_name, false);
   for (usize i = 0; i < r.values.len; i++)
      if (string_eq(r.values.items[i].label, S("result")))
         r.values.items[i].label = out_name;
   return r;
}
