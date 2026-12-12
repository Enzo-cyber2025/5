/* The program of the library test: everything it prints depends on the library working. */
#include "../src/mini.h"
IMPORT const char *lib_name(int i);
IMPORT int lib_add(int a, int b);
IMPORT int lib_count(void);
typedef int (*cb_t)(int);
IMPORT int lib_apply(cb_t f, int v);
IMPORT cb_t lib_fn(int i);
IMPORT uint64_t lib_sum(int n);
IMPORT int lib_pick(int i);
static int plus7(int v) { return v + 7; }
int test_main(void) {
  out_str("start count "); out_i64(lib_count()); out_char('\n');
  for (int i = 0; i < 4; i++) { out_str(lib_name(i)); out_char(' '); }
  out_char('\n');
  out_str("add "); out_i64(lib_add(40, 2)); out_str(" count "); out_i64(lib_count()); out_char('\n');
  out_str("apply "); out_i64(lib_apply(plus7, 5)); out_char('\n');
  out_str("fn "); out_i64(lib_fn(0)(21)); out_char(' '); out_i64(lib_fn(1)(21)); out_char('\n');
  out_str("sum "); out_u64(lib_sum(1000)); out_char('\n');
  out_str("pick");
  for (int i = -1; i < 9; i++) { out_char(' '); out_i64(lib_pick(i)); }
  out_char('\n');
  return 0;
}
