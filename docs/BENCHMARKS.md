# Memory benchmark and optimization baseline

## Scope

This document records the linked-size and compiler-frame baseline for the
single-controller CharLCD implementation. It is not a hardware performance
qualification or a guarantee of flash placement, maximum stack or execution time.

Measured production revision:
[13b2acfa5fcfbc399c2cc042b012177a6ee34f59](https://github.com/sajjadiam/charlcd/commit/13b2acfa5fcfbc399c2cc042b012177a6ee34f59).
The latest optimization experiments did not change production code.

## Reproduce

Run from the repository root with Python 3.10+, Clang, LLD and GNU Binutils
(`size` and `nm`) available on PATH.

Reference profiles, Cortex-M0, -Oz, with and without LTO:

```sh
python benchmarks/run_benchmarks.py --output build/benchmark-profiles
```

All 48 compile-time configurations, with and without LTO:

```sh
python benchmarks/run_benchmarks.py --matrix full --optimization Oz --lto both --output build/benchmark-full
```

Compare optimization levels:

```sh
python benchmarks/run_benchmarks.py --optimization O2 --optimization Os --optimization Oz --lto both --output build/benchmark-optimization
```

Choose a new output directory for each run. Keep the CSV, manifest, tool log,
ELF, linker map, command logs and available stack-usage files. Compare identical
workloads, configurations, optimization settings and toolchains. The manifest
records the actual input SHA-256 hashes, including uncommitted changes.

## Measurement method

The reference application uses a virtual GPIO/time port with a 16x2 display.
It exercises initialization, clear/home, cursor positioning, data writes,
custom glyphs, display settings, optional features and deinitialization.
The benchmark is not an exhaustive application using every public API.

- ARM Cortex-M0, Thumb, freestanding ISO C11.
- Clang 17.0.0, LLD 17.0.0 (LLVM revision 10999b6d034fe318f3d56c83bddb6572593a8bb0).
- GNU Binutils 2.44, Python 3.13.5, Linux.
- Function/data sections and linker section garbage collection.
- Berkeley size estimate: flash = text + data; static RAM = data + bss.
- No MCU startup, vector table, board linker script, real port or interrupt stack.
- Optional benchmark-local EABI memory-clear routines provide the necessary
  runtime symbols. They are not part of the production library.
- Stack values are individual static compiler frames from -fstack-usage,
  without LTO. They are not worst-case call-chain stack usage.

Minimal means four-bit parallel and all three optional features disabled.
Full means both parallel widths compiled and busy flag, backlight and shadow
enabled; the reference instance itself uses four-bit parallel in this profile.

## Current reference results

All values are bytes. Fresh measurements reproduced the following eight
reference ELF results using -Oz.

| Profile | Flash, no LTO | Flash, LTO | Static RAM, no LTO | Static RAM, LTO |
| --- | ---: | ---: | ---: | ---: |
| Blocking Minimal | 3836 | 2868 | 36 | 44 |
| Blocking Full | 5310 | 3820 | 68 | 76 |
| Non-blocking Minimal | 4434 | 3802 | 80 | 80 |
| Non-blocking Full | 5886 | 4920 | 112 | 112 |

All eight builds had zero initialized data bytes. The -Oz non-blocking builds
included 26 bytes of named EABI memory-clear symbols (also included in the flash
estimate). The full profiles include a 32-byte shadow array. Static RAM includes
the virtual reference port and descriptor storage; it excludes stack.

### Individual stack frames (-Oz, without LTO)

| Function | Blocking Minimal | Blocking Full | Non-blocking Minimal | Non-blocking Full |
| --- | ---: | ---: | ---: | ---: |
| charlcd_submit | 72 | 96 | 16 | 16 |
| charlcd_create | 60 | 68 | 64 | 72 |
| charlcd_parallel_run | 64 | 80 | n/a | n/a |
| charlcd_parallel_process | n/a | n/a | 40 | 48 |
| charlcd_process | n/a | n/a | 48 | 48 |
| Maximum core frame | 72 | 96 | 64 | 72 |
| Maximum parallel frame | 64 | 80 | 40 | 48 |

Do not sum maximum module frames to infer exact peak stack. A call graph,
compiler-generated helper calls, port callbacks, interrupt nesting and the
target's ABI must be considered separately.

## Optimization history

Initial linked baseline was measured before the three production optimizations,
with the same reference workload and -Oz -flto.

| Profile | Initial flash | Current flash | Saved |
| --- | ---: | ---: | ---: |
| Blocking Minimal | 2918 | 2868 | 50 |
| Blocking Full | 4056 | 3820 | 236 |
| Non-blocking Minimal | 3868 | 3802 | 66 |
| Non-blocking Full | 5192 | 4920 | 272 |

- [3a4bce6](https://github.com/sajjadiam/charlcd/commit/3a4bce65515b9d101260d0b1bf936ef9c134dde9):
  borrow caller-owned temporary request storage in blocking submission.
- [17715ad](https://github.com/sajjadiam/charlcd/commit/17715ad6c42ee1cd91d1b4f3bf8547b9a4bda062):
  encode parallel actions as a scalar. Some secondary configurations exhibited
  flash or frame regressions; improvement in the reference profiles does not
  imply monotonic improvement across the entire matrix.
- [13b2acf](https://github.com/sajjadiam/charlcd/commit/13b2acfa5fcfbc399c2cc042b012177a6ee34f59):
  simplify positive-length DDRAM range validation.

### Non-blocking process review

On 2026-12-08, 18 alternative source variants were screened in 38 Cortex-M0
object builds (including the baseline, two reference feature profiles each).
Eight source versions, including baseline, were evaluated in 64 linked
reference builds (four profiles, with and without LTO).

Selected experimental results for non-blocking mode:

| Source variant | Minimal frame | Full frame | Minimal flash (LTO) | Full flash (LTO) |
| --- | ---: | ---: | ---: | ---: |
| Current source | 48 | 48 | 3802 | 4920 |
| 16-bit action: kind low, target bit 4, value high byte | 40 | 56 | 3742 | 4900 |
| 16-bit action: kind high nibble, target bit 11, value low byte | 40 | 48 | 3742 | 4936 |
| 32-bit action: kind low, target bit 4, value high byte | 48 | 48 | 3806 | 4900 |
| Phase range expression | 48 | 48 | 3802 | 4920 |
| Conditional planner counter writeback | 48 | 56 | 3722 | 5036 |

Frames are measured without LTO; flash is measured with LTO. These are size
experiments, not behavioral verification of candidate implementations. No
candidate reduced both reference process frames. The existing source is retained:
the modest, configuration-dependent savings do not justify adding another
planner representation solely for this target/compiler.

## Verification and limitations

The production C files, public controller header, reference application,
benchmark script and four test sources used in the latest local measurements
matched the corresponding repository Git blob identifiers. Five dependency
headers were reconstructed locally; their content matched the repository after
removing comments and whitespace, rather than as identical byte streams.

Six native CMake configurations (GCC and Clang without sanitizers and Clang
with ASan+UBSan; minimal blocking and full non-blocking) were rebuilt and
ran all four CTest tests: 24/24 passed.

The production revision's
[CI run](https://github.com/sajjadiam/charlcd/actions/runs/48003797765)
completed successfully. This includes host testing and ARM static-archive
cross-compilation; the reference ELF links described above are separate.

No ARM firmware execution, physical LCD test, target WCET or complete worst-case
stack bound has been established. No fixed acceptance budget has been specified.
Further optimization should be driven by a measured application constraint,
not by reducing source size or repeatedly changing a small compiler frame.

## References

- [GNU size documentation](https://sourceware.org/binutils/docs/binutils/size.html)
- [Clang command-line reference](https://clang.llvm.org/docs/ClangCommandLineReference.html)
- [Arm AAPCS32](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
- [Benchmark source](../benchmarks/charlcd_benchmark.c)
- [Measurement runner](../benchmarks/run_benchmarks.py)
