/* dense switch statements (compiler jump tables) and dispatch through tables of function pointers */
#include "mini.h"

enum { OP_HALT, OP_PUSH, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_DUP, OP_SWAP, OP_DROP, OP_OVER, OP_JMP, OP_JZ, OP_JNZ,
       OP_LOAD, OP_STORE, OP_LT, OP_EQ, OP_AND, OP_OR, OP_XOR, OP_SHL, OP_SHR, OP_NEG, OP_NOT, OP_INC, OP_DEC, OP_OUT, OP_CALL, OP_RET, OP_ROT, OP_NOP };

typedef struct VM { int64_t stack[256]; int sp; int64_t mem[64]; int ret[64]; int rsp; uint64_t out; uint64_t steps; } VM;

static NOINLINE int run(VM *vm, const int32_t *code, int n, uint64_t max_steps) {
  int pc = 0;
#define PUSH(v) (vm->stack[vm->sp++ & 255] = (v))
#define POP() (vm->stack[--vm->sp & 255])
  while (pc >= 0 && pc < n && vm->steps < max_steps) {
    int32_t op = code[pc++];
    int64_t a, b;
    vm->steps++;
    switch (op) {
      case OP_HALT: return pc;
      case OP_PUSH: PUSH(code[pc++]); break;
      case OP_ADD: b = POP(); a = POP(); PUSH(a + b); break;
      case OP_SUB: b = POP(); a = POP(); PUSH(a - b); break;
      case OP_MUL: b = POP(); a = POP(); PUSH((int64_t)((uint64_t)a * (uint64_t)b)); break;
      case OP_DIV: b = POP(); a = POP(); PUSH(b && !(a == INT64_MIN && b == -1) ? a / b : 0); break;
      case OP_MOD: b = POP(); a = POP(); PUSH(b && !(a == INT64_MIN && b == -1) ? a % b : 0); break;
      case OP_DUP: a = POP(); PUSH(a); PUSH(a); break;
      case OP_SWAP: b = POP(); a = POP(); PUSH(b); PUSH(a); break;
      case OP_DROP: (void)POP(); break;
      case OP_OVER: b = POP(); a = POP(); PUSH(a); PUSH(b); PUSH(a); break;
      case OP_JMP: pc = code[pc]; break;
      case OP_JZ: a = POP(); pc = a == 0 ? code[pc] : pc + 1; break;
      case OP_JNZ: a = POP(); pc = a != 0 ? code[pc] : pc + 1; break;
      case OP_LOAD: PUSH(vm->mem[code[pc++] & 63]); break;
      case OP_STORE: vm->mem[code[pc++] & 63] = POP(); break;
      case OP_LT: b = POP(); a = POP(); PUSH(a < b); break;
      case OP_EQ: b = POP(); a = POP(); PUSH(a == b); break;
      case OP_AND: b = POP(); a = POP(); PUSH(a & b); break;
      case OP_OR: b = POP(); a = POP(); PUSH(a | b); break;
      case OP_XOR: b = POP(); a = POP(); PUSH(a ^ b); break;
      case OP_SHL: b = POP(); a = POP(); PUSH((int64_t)((uint64_t)a << (b & 63))); break;
      case OP_SHR: b = POP(); a = POP(); PUSH((int64_t)((uint64_t)a >> (b & 63))); break;
      case OP_NEG: a = POP(); PUSH((int64_t)(0 - (uint64_t)a)); break;
      case OP_NOT: a = POP(); PUSH(~a); break;
      case OP_INC: a = POP(); PUSH(a + 1); break;
      case OP_DEC: a = POP(); PUSH(a - 1); break;
      case OP_OUT: a = POP(); vm->out = vm->out * 1000003ull + (uint64_t)a; break;
      case OP_CALL: vm->ret[vm->rsp++ & 63] = pc + 1; pc = code[pc]; break;
      case OP_RET: pc = vm->ret[--vm->rsp & 63]; break;
      case OP_ROT: { int64_t c = POP(); b = POP(); a = POP(); PUSH(b); PUSH(c); PUSH(a); break; }
      case OP_NOP: break;
      default: return -100 - op;
    }
  }
  return -1;
}

/* primes below N by trial division; mem[0]=n mem[1]=d mem[2]=count */
static const int32_t prog_primes[] = {
  OP_PUSH, 2, OP_STORE, 0,
  /* 4 */ OP_LOAD, 0, OP_PUSH, 2000, OP_LT, OP_JZ, 51,
  /* 11 */ OP_PUSH, 2, OP_STORE, 1,
  /* 15 */ OP_LOAD, 1, OP_LOAD, 1, OP_MUL, OP_LOAD, 0, OP_SWAP, OP_LT, OP_JNZ, 40,
  /* 26 */ OP_LOAD, 0, OP_LOAD, 1, OP_MOD, OP_JZ, 44,
  /* 33 */ OP_LOAD, 1, OP_INC, OP_STORE, 1, OP_JMP, 15,
  /* 40 */ OP_LOAD, 0, OP_OUT, OP_NOP,
  /* 44 */ OP_LOAD, 0, OP_INC, OP_STORE, 0, OP_JMP, 4,
  /* 51 */ OP_HALT};
/* iterative fibonacci with a subroutine call per step */
static const int32_t prog_fib[] = {
  OP_PUSH, 0, OP_STORE, 0, OP_PUSH, 1, OP_STORE, 1, OP_PUSH, 80, OP_STORE, 2,
  /* 12 */ OP_LOAD, 2, OP_JZ, 26, OP_CALL, 27, OP_LOAD, 2, OP_DEC, OP_STORE, 2, OP_JMP, 12, OP_NOP,
  /* 26 */ OP_HALT,
  /* 27 */ OP_LOAD, 0, OP_LOAD, 1, OP_DUP, OP_STORE, 0, OP_ADD, OP_DUP, OP_STORE, 1, OP_OUT, OP_RET};

typedef uint64_t (*unop)(uint64_t);
static uint64_t f_sq(uint64_t x) { return x * x; }
static uint64_t f_rev(uint64_t x) { return __builtin_bswap64(x); }
static uint64_t f_half(uint64_t x) { return x >> 1; }
static uint64_t f_tri(uint64_t x) { return x * 3 + 1; }
static uint64_t f_mask(uint64_t x) { return x & 0x00FF00FF00FF00FFull; }
static uint64_t f_rot(uint64_t x) { return (x << 11) | (x >> 53); }
static uint64_t f_neg(uint64_t x) { return 0 - x; }
static uint64_t f_xs(uint64_t x) { return x ^ (x >> 17); }
static const unop table[8] = {f_sq, f_rev, f_half, f_tri, f_mask, f_rot, f_neg, f_xs};

static NOINLINE const char *classify(int v) {
  switch (v) {                       /* sparse: compiled to compare chains */
    case -40: return "neg-forty";
    case 0: return "zero";
    case 7: return "seven";
    case 100: return "hundred";
    case 1000: return "thousand";
    case 65536: return "64k";
    case 1000000: return "million";
    default: return v < 0 ? "negative" : (v & 1) ? "odd" : "even";
  }
}
static NOINLINE int weekday_len(int d) {
  switch (d) {                       /* dense: compiled to a jump table or a lookup table */
    case 0: return 6; case 1: return 6; case 2: return 7; case 3: return 9;
    case 4: return 8; case 5: return 6; case 6: return 8; case 7: return 1;
    case 8: return 40; case 9: return 3; case 10: return 77; case 11: return 5;
    default: return -1;
  }
}

int test_main(void) {
  static VM vm;
  int r = run(&vm, prog_primes, sizeof prog_primes / sizeof prog_primes[0], 10000000);
  pf("primes: pc=%d steps=%llu out=%016llx sp=%d\n", r, vm.steps, vm.out, vm.sp);
  memset(&vm, 0, sizeof vm);
  r = run(&vm, prog_fib, sizeof prog_fib / sizeof prog_fib[0], 100000);
  pf("fib: pc=%d steps=%llu out=%016llx f=%lld\n", r, vm.steps, vm.out, vm.mem[1]);
  static const int32_t bad[] = {OP_PUSH, 5, 77, OP_HALT};
  memset(&vm, 0, sizeof vm);
  pf("bad opcode: %d\n", run(&vm, bad, 4, 10));
  uint64_t x = 0x0123456789ABCDEFull, s = 99;
  for (int i = 0; i < 4000; i++) x = table[rng_next(&s) & 7](x) + (uint64_t)i;
  pf("dispatch: %016llx\n", x);
  static const int vals[] = {-40, 0, 7, 100, 1000, 65536, 1000000, -3, 9, 12};
  for (int i = 0; i < 10; i++) pf("%d:%s ", vals[i], classify(vals[i]));
  pf("\n");
  for (int i = -1; i < 14; i++) pf("%d ", weekday_len(i));
  pf("\n");
  return 0;
}
