// A tiny CHECK for the single-file library tests.
#include <stdio.h>

static int failures;

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

static int test_report(const char *name) {
   if (failures) {
      fprintf(stderr, "%s: %d failure(s)\n", name, failures);
      return 1;
   }
   printf("%s: ok\n", name);
   return 0;
}
