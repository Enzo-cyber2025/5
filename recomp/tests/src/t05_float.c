/* SSE scalar floating point: arithmetic, sqrt, conversions, comparisons, NaN and infinity */
#include "mini.h"

static NOINLINE double my_sin(double x) {
  const double pi = 3.14159265358979323846;
  while (x > pi) x -= 2 * pi;
  while (x < -pi) x += 2 * pi;
  double term = x, sum = x, x2 = x * x;
  for (int i = 1; i < 12; i++) { term *= -x2 / (double)((2 * i) * (2 * i + 1)); sum += term; }
  return sum;
}
static NOINLINE double my_sqrt(double x) { return __builtin_sqrt(x); }
static NOINLINE float my_sqrtf(float x) { return __builtin_sqrtf(x); }
typedef struct Body { double x, y, z, vx, vy, vz, m; } Body;
static NOINLINE double energy(const Body *b, int n) {
  double e = 0;
  for (int i = 0; i < n; i++) {
    e += 0.5 * b[i].m * (b[i].vx * b[i].vx + b[i].vy * b[i].vy + b[i].vz * b[i].vz);
    for (int j = i + 1; j < n; j++) {
      double dx = b[i].x - b[j].x, dy = b[i].y - b[j].y, dz = b[i].z - b[j].z;
      e -= b[i].m * b[j].m / my_sqrt(dx * dx + dy * dy + dz * dz);
    }
  }
  return e;
}
static NOINLINE void advance(Body *b, int n, double dt) {
  for (int i = 0; i < n; i++)
    for (int j = i + 1; j < n; j++) {
      double dx = b[i].x - b[j].x, dy = b[i].y - b[j].y, dz = b[i].z - b[j].z;
      double d2 = dx * dx + dy * dy + dz * dz, mag = dt / (d2 * my_sqrt(d2));
      b[i].vx -= dx * b[j].m * mag; b[i].vy -= dy * b[j].m * mag; b[i].vz -= dz * b[j].m * mag;
      b[j].vx += dx * b[i].m * mag; b[j].vy += dy * b[i].m * mag; b[j].vz += dz * b[i].m * mag;
    }
  for (int i = 0; i < n; i++) { b[i].x += dt * b[i].vx; b[i].y += dt * b[i].vy; b[i].z += dt * b[i].vz; }
}
static NOINLINE int mandel(float cr, float ci) {
  float zr = 0, zi = 0;
  int i = 0;
  for (; i < 60 && zr * zr + zi * zi <= 4.0f; i++) { float t = zr * zr - zi * zi + cr; zi = 2 * zr * zi + ci; zr = t; }
  return i;
}
static NOINLINE int64_t d2i(double v) { return (int64_t)v; }
static NOINLINE int32_t d2i32(double v) { return (int32_t)v; }
static NOINLINE int32_t f2i32(float v) { return (int32_t)v; }
static NOINLINE uint32_t d2u32(double v) { return (uint32_t)v; }
static NOINLINE double i2d(int64_t v) { return (double)v; }
static NOINLINE float i2f(int32_t v) { return (float)v; }
static NOINLINE double u2dd(uint64_t v) { return (double)v; }
static NOINLINE float d2f(double v) { return (float)v; }
static NOINLINE double f2d(float v) { return (double)v; }
static NOINLINE double dmin(double a, double b) { return a < b ? a : b; }
static NOINLINE double dmax(double a, double b) { return a > b ? a : b; }
static NOINLINE int cmpmask(double a, double b) { return (a < b) | ((a <= b) << 1) | ((a > b) << 2) | ((a >= b) << 3) | ((a == b) << 4) | ((a != b) << 5); }
static NOINLINE int cmpmaskf(float a, float b) { return (a < b) | ((a <= b) << 1) | ((a > b) << 2) | ((a >= b) << 3) | ((a == b) << 4) | ((a != b) << 5); }
static NOINLINE double bits(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

int test_main(void) {
  Body b[5] = {
    {0, 0, 0, 0, 0, 0, 39.47841760435743},
    {4.84143144246472090e+00, -1.16032004402742839e+00, -1.03622044471123109e-01, 6.06326392995832e-01, 2.81198684491626e+00, -2.52183616598876e-02, 3.76936748703894e-02},
    {8.34336671824457987e+00, 4.12479856412430479e+00, -4.03523417114321381e-01, -1.01077434617879e+00, 1.82566237123041e+00, 8.41576137658415e-03, 1.12863261319687e-02},
    {1.28943695621391310e+01, -1.51111514016986312e+01, -2.23307578892655734e-01, 1.08279100644153e+00, 8.68713018169608e-01, -1.08326374013636e-02, 1.72372405705971e-03},
    {1.53796971148509165e+01, -2.59193146099879641e+01, 1.79258772950371181e-01, 9.79090732243897e-01, 5.94698998647676e-01, -3.47559555040781e-02, 2.03368686992463e-03}};
  out_str("energy0 "); out_f64(energy(b, 5)); out_char('\n');
  for (int i = 0; i < 2000; i++) advance(b, 5, 0.01);
  out_str("energy1 "); out_f64(energy(b, 5)); out_char('\n');
  for (int i = 0; i < 5; i++) { out_str("body "); out_f64(b[i].x); out_char(' '); out_f64(b[i].vy); out_char('\n'); }
  for (int y = 0; y < 20; y++) {
    for (int x = 0; x < 64; x++) out_char(" .:-=+*#%@"[mandel(-2.2f + 3.2f * (float)x / 64.0f, -1.2f + 2.4f * (float)y / 20.0f) / 6 % 10]);
    out_char('\n');
  }
  for (int i = 0; i < 8; i++) { out_str("sin "); out_f64(my_sin((double)i * 0.7 - 2.0)); out_char('\n'); }
  static const uint64_t specials[] = {0x0000000000000000ull, 0x8000000000000000ull, 0x3FF0000000000000ull, 0xBFF0000000000000ull, 0x7FF0000000000000ull,
                                      0xFFF0000000000000ull, 0x7FF8000000000000ull, 0x7FF4000000000001ull, 0x0000000000000001ull, 0x000FFFFFFFFFFFFFull,
                                      0x7FEFFFFFFFFFFFFFull, 0x4059000000000000ull, 0xC1E0000000000000ull, 0x41E0000000000000ull, 0x43E0000000000000ull, 0x3FE0000000000000ull,
                                      0x4004000000000000ull, 0xC004000000000000ull, 0x4415AF1D78B58C40ull};
  int ns = sizeof specials / sizeof specials[0];
  for (int i = 0; i < ns; i++) {
    double v = bits(specials[i]);
    out_hex(specials[i], 16); out_str(" ->");
    pf(" i64=%016llx i32=%08x u32=%08x f32i=%08x", (uint64_t)d2i(v), (uint32_t)d2i32(v), d2u32(v), (uint32_t)f2i32(d2f(v)));
    out_str(" f="); out_f32(d2f(v)); out_str(" sqrt="); out_f64(my_sqrt(v)); out_str(" sqrtf="); out_f32(my_sqrtf(d2f(v))); out_char('\n');
  }
  for (int i = 0; i < ns; i++) {
    uint64_t acc = 0;
    for (int j = 0; j < ns; j++) {
      double a = bits(specials[i]), c = bits(specials[j]);
      double r[6] = {a + c, a - c, a * c, a / c, dmin(a, c), dmax(a, c)};
      for (int k = 0; k < 6; k++) { uint64_t u; memcpy(&u, &r[k], 8); acc = acc * 1099511628211ull ^ u; }
      float fa = d2f(a), fc = d2f(c), fr[4] = {fa + fc, fa - fc, fa * fc, fa / fc};
      for (int k = 0; k < 4; k++) { uint32_t u; memcpy(&u, &fr[k], 4); acc = acc * 1099511628211ull ^ u; }
      acc = acc * 31 + (uint64_t)cmpmask(a, c) + ((uint64_t)cmpmaskf(fa, fc) << 8);
    }
    pf("row %2d %016llx\n", i, acc);
  }
  static const int64_t ints[] = {0, 1, -1, 123456789, -987654321, 0x7FFFFFFF, -0x80000000ll, 0x7FFFFFFFFFFFFFFFll, INT64_MIN, 16777217, 9007199254740993ll};
  for (unsigned i = 0; i < sizeof ints / sizeof ints[0]; i++) {
    out_i64(ints[i]); out_char(' '); out_f64(i2d(ints[i])); out_char(' '); out_f32(i2f((int32_t)ints[i])); out_char(' ');
    out_f64(u2dd((uint64_t)ints[i])); out_char(' '); out_f64(f2d(i2f((int32_t)ints[i]))); out_char('\n');
  }
  float fs = 0; double ds = 0;
  for (int i = 1; i <= 100000; i++) { fs += 1.0f / (float)i; ds += 1.0 / (double)i; }
  out_str("harmonic "); out_f32(fs); out_char(' '); out_f64(ds); out_char('\n');
  return 0;
}
