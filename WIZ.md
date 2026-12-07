# clice for Wiz

Wiz uses this fork to index MSVC projects.
[Upstream base](https://github.com/clice-io/clice/commit/70670310a07c6c990a16a6a7e6ff12ad678fc5d2)

## Build from the Wiz workspace

Run `mise run build:clice` from Wiz. The task builds the patched xclang
toolchain and libclang from `vendor/xclang` and passes the matching pair to
Bazel. On Windows, CMake uses a system C++ compiler to bootstrap Clang.
Wiz reuses the local build while its inputs match.

## MSVC source analysis

- Read the target architecture from `cl.exe` and translate its language switches.
  [Command tests](unittests/command/toolchains/cl_tests.cpp)
- In the Windows Wiz build, each active native `#import` invokes
  `wiz_msvc::preprocess::import` in the worker. It reads the type library with
  Windows Automation and writes its C++ headers under
  `%LOCALAPPDATA%/Wiz/cache/msvc-import`. The index records the binary inputs.
  The first index can run with an empty object directory.
- In a standalone clice build, look for previously generated headers in the
  `/Ft` directory if specified, otherwise in the `/Fo` object directory.
  [Normalization tests](unittests/command/normalize_tests.cpp)
- Link and register the x86 target information, MC layer, and assembly parser
  for 32-bit MSVC `__asm`.
  [Bazel dependencies](bazel/BUILD.bazel) · [Compilation tests](unittests/compile/compilation_unit_tests.cpp)
- Preserve `T^` in template resolution, display, and symbol identity.
  [Template resolver tests](unittests/semantic/template_resolver_tests.cpp)

Record Wiz-specific build and compatibility changes here. For upstream changes, follow the
[upstream toolchain guide](.agents/skills/upgrade-llvm/SKILL.md).
