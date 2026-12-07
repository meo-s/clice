"""The optional Rust static library implementing MSVC #import on Windows."""

def _wiz_msvc_library(ctx):
    archive = ctx.getenv("WIZ_MSVC_LIBRARY")
    header = ctx.getenv("WIZ_MSVC_HEADER")
    if header:
        source = ctx.path(header)
        if not source.exists:
            fail("Missing Wiz MSVC header: " + str(source))
        ctx.watch(source)
        ctx.symlink(source, "wiz_msvc_ffi.h")
    elif archive:
        archive = ctx.path(archive)
        header = archive.dirname.get_child("wiz_msvc_ffi.h")
        for source, name in [(archive, "libwiz_msvc.a"), (header, "wiz_msvc_ffi.h")]:
            if not source.exists:
                fail("Missing Wiz MSVC build artifact: " + str(source))
            ctx.watch(source)
            ctx.symlink(source, name)

    ctx.file("BUILD.bazel", """
load("@rules_cc//cc:cc_library.bzl", "cc_library")

archive = glob(["libwiz_msvc.a"], allow_empty = True)
header = glob(["wiz_msvc_ffi.h"], allow_empty = True)

cc_library(
    name = "import_resolver",
    srcs = archive,
    hdrs = header,
    defines = ["WIZ_MSVC_IMPORT"] if header else [],
    includes = ["."] if archive else [],
    linkopts = ["-lkernel32", "-lntdll", "-luserenv", "-lws2_32", "-ldbghelp", "-lsynchronization"] if archive else [],
    visibility = ["//visibility:public"],
)
""")

wiz_msvc_library = repository_rule(implementation = _wiz_msvc_library)
