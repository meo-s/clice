"""Exports clice's configured static link inputs for the Wiz Cargo binary."""

load("@rules_cc//cc/common:cc_info.bzl", "CcInfo")

def _wiz_embed_impl(ctx):
    manifest = ctx.actions.declare_file(ctx.label.name + ".txt")
    lines = ["target " + ctx.attr.rust_target]
    files = []
    seen = {}
    for item in depset(transitive = [
        dep[CcInfo].linking_context.linker_inputs
        for dep in ctx.attr.deps
    ]).to_list():
        for library in item.libraries:
            archive = library.static_library or library.pic_static_library
            if not archive:
                fail("No static archive for " + str(item.owner))
            if archive.path in seen:
                continue
            seen[archive.path] = True
            # The embedded index explicitly references the driver functions.
            whole = library.alwayslink and item.owner.name != "driver"
            lines.append(("whole " if whole else "archive ") + archive.path)
            files.append(archive)
        for flag in item.user_link_flags:
            lines.append("flag " + flag)
        files.extend(item.additional_inputs)
    for flag in ctx.attr.linkopts:
        lines.append("flag " + flag)
    msvc = ctx.attr.rust_target.endswith("-windows-msvc")
    builtins = "clang_rt.builtins-%s.lib" % ctx.attr.rust_target.split("-")[0]
    has_builtins = False
    for file in ctx.files.resources:
        if msvc and file.basename == builtins:
            lines.append("archive " + file.path)
            has_builtins = True
        else:
            lines.append("resource " + file.path)
        files.append(file)
    if msvc and not has_builtins:
        fail("The MSVC toolchain is missing " + builtins)
    ctx.actions.write(manifest, "\n".join(lines) + "\n")
    return [DefaultInfo(files = depset([manifest] + files))]

wiz_embed = rule(
    implementation = _wiz_embed_impl,
    attrs = {
        "deps": attr.label_list(providers = [CcInfo]),
        "linkopts": attr.string_list(),
        "resources": attr.label_list(),
        "rust_target": attr.string(mandatory = True),
    },
)
