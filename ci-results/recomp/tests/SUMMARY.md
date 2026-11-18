# Static recompiler: original vs recompiled, byte for byte

| recompiled for | programs | identical output | bytes compared | x86 instructions translated | originals run by |
|---|---|---|---|---|---|
| linux-arm64 (aarch64) | 32 | 31 | 201700 | 338530 | native, wine |

## Differences on linux-arm64

- `clang-Os/t02_hash`: {}

## Matrix

| program | clang-O0 / linux-arm64 | clang-O2 / linux-arm64 | clang-Os / linux-arm64 |
|---|---|---|---|
| t01_int | identical | identical | identical |
| t02_hash | identical | identical | DIFFERENT |
| t03_sort | identical | identical | - |
| t04_vm | identical | identical | - |
| t05_float | identical | identical | - |
| t06_str | identical | identical | - |
| t07_rec | identical | identical | - |
| t08_simd | identical | identical | - |
| t09_thr | identical | identical | - |
| t10_bits | identical | identical | - |
| t11_x87 | identical | identical | - |
| t12_icall | identical | identical | - |
| t13_avx | identical | identical | - |
| t14_avx2 | identical | identical | - |
| t15_avx512 | identical | identical | - |
