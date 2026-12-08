# clice for Wiz

Wiz uses this fork to index MSVC projects.
[Upstream base](https://github.com/clice-io/clice/commit/70670310a07c6c990a16a6a7e6ff12ad678fc5d2)

## Build from the Wiz workspace

Run `mise run build:clice` from Wiz. The task builds the patched xclang
toolchain and libclang from `vendor/xclang` and passes the matching pair to
Bazel. On Windows, CMake builds patched LLVM and Clang with the installed
Visual Studio C++ toolset and Windows SDK. Bazel builds clice for the same
MSVC ABI and statically linked CRT. Wiz reuses matching local build artifacts.

## Regenerate the MSVC modules

From `vendor/clice`, use an existing clice binary and the configured xclang
and MSVC SDK environment. Run the command for the Windows host architecture.

```powershell
node tools/modules/modules.ts --clice path/to/clice.exe generate msvc-x64
node tools/modules/modules.ts --clice path/to/clice.exe generate msvc-arm64
```

## MSVC source analysis

- Read the target architecture from `cl.exe` and translate its language switches.
  [Command tests](unittests/command/toolchains/cl_tests.cpp)
- In the Windows Wiz build, each active native `#import` invokes
  `wiz_msvc::preprocess::import` in the worker. It reads the type library with
  Windows Automation and writes its C++ headers under
  `%LOCALAPPDATA%/Wiz/cache/msvc-import`. The index records the binary inputs.
  If a classic `.tlb` output is missing and the project provides its MIDL
  settings, Wiz preprocesses the IDL in a separate Clang invocation and
  generates the type library in its cache. The index tracks the IDL sources,
  dependencies, and missing paths that could change the lookup. The first
  index can run with an empty object directory.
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
