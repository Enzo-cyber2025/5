# Static recompiler: original vs recompiled, byte for byte

| recompiled for | programs | identical output | bytes compared | x86 instructions translated | originals run by |
|---|---|---|---|---|---|
| linux-arm64 (aarch64) | 90 | 90 | 597954 | 868928 | native, wine |
| linux-x86_64 (x86_64) | 90 | 90 | 597954 | 868928 | native, wine |

## Matrix

| program | clang-O0 / linux-arm64 | clang-O2 / linux-arm64 | clang-Os / linux-arm64 | gcc-O0 / linux-arm64 | gcc-O2 / linux-arm64 | gcc-O3 / linux-arm64 | clang-O0 / linux-x86_64 | clang-O2 / linux-x86_64 | clang-Os / linux-x86_64 | gcc-O0 / linux-x86_64 | gcc-O2 / linux-x86_64 | gcc-O3 / linux-x86_64 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| t01_int | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t02_hash | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t03_sort | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t04_vm | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t05_float | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t06_str | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t07_rec | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t08_simd | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t09_thr | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t10_bits | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t11_x87 | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t12_icall | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t13_avx | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t14_avx2 | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
| t15_avx512 | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical | identical |
