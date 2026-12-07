/// Regenerates modules/ from modules/demand.cpp and the libraries' headers.
///
/// The configurations CI builds are generated on x64 Linux and then merged
/// into modules/. The Windows Wiz configurations use the local MSVC SDK and
/// publish to their own directories under modules/:
///
///   node tools/modules/modules.ts [--clice <path>] generate [<configuration>...]
///   node tools/modules/modules.ts [--clice <path>] merge
///
/// With no configuration, generate builds the CI configurations. A
/// configuration's wrapping lands in build/modules/<configuration>. Use a
/// clice built before an upgrade if its new headers do not build the old
/// module wrappers.

import { spawnSync, type StdioOptions } from "node:child_process";
import { createHash } from "node:crypto";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";
import { REPO_ROOT } from "../repo.ts";

/// Each configuration's wrapping, its work directory beside it, and the
/// merge file.
const OUT = path.join(REPO_ROOT, "build", "modules");

/// The machine every configuration is generated on; it cross-compiles the
/// others.
const HOST_TRIPLE = "x86_64-unknown-linux-gnu";

export interface Configuration {
    name: string;
    buildType: "RelWithDebInfo" | "Debug";
    triple: string;
    /// A preprocessor condition holding in its compilations alone.
    condition: string;
}

/// glibc's headers alone have <gnu/libc-version.h>: neither musl nor clang
/// defines a macro for musl.
const GLIBC = "__has_include(<gnu/libc-version.h>)";

export const CONFIGURATIONS: readonly Configuration[] = [
    {
        name: "linux-x64",
        buildType: "RelWithDebInfo",
        triple: "x86_64-unknown-linux-gnu",
        condition: `defined(__linux__) && defined(__x86_64__) && ${GLIBC} && defined(NDEBUG)`,
    },
    {
        name: "linux-x64-debug",
        buildType: "Debug",
        triple: "x86_64-unknown-linux-gnu",
        condition: `defined(__linux__) && defined(__x86_64__) && ${GLIBC} && !defined(NDEBUG)`,
    },
    {
        name: "linux-arm64",
        buildType: "RelWithDebInfo",
        triple: "aarch64-unknown-linux-gnu",
        condition: `defined(__linux__) && defined(__aarch64__) && ${GLIBC} && defined(NDEBUG)`,
    },
    {
        name: "linux-x64-musl",
        buildType: "RelWithDebInfo",
        triple: "x86_64-unknown-linux-musl",
        condition: `defined(__linux__) && defined(__x86_64__) && !${GLIBC} && defined(NDEBUG)`,
    },
    {
        name: "linux-arm64-musl",
        buildType: "RelWithDebInfo",
        triple: "aarch64-unknown-linux-musl",
        condition: `defined(__linux__) && defined(__aarch64__) && !${GLIBC} && defined(NDEBUG)`,
    },
    {
        name: "macos-arm64",
        buildType: "RelWithDebInfo",
        triple: "aarch64-apple-darwin",
        condition: "defined(__APPLE__) && defined(__aarch64__) && defined(NDEBUG)",
    },
    {
        name: "macos-arm64-debug",
        buildType: "Debug",
        triple: "aarch64-apple-darwin",
        condition: "defined(__APPLE__) && defined(__aarch64__) && !defined(NDEBUG)",
    },
    {
        name: "macos-x64",
        buildType: "RelWithDebInfo",
        triple: "x86_64-apple-darwin",
        condition: "defined(__APPLE__) && defined(__x86_64__) && defined(NDEBUG)",
    },
    {
        name: "windows-x64",
        buildType: "RelWithDebInfo",
        triple: "x86_64-w64-mingw32",
        condition: "defined(_WIN32) && defined(__x86_64__) && defined(NDEBUG)",
    },
    {
        name: "windows-arm64",
        buildType: "RelWithDebInfo",
        triple: "aarch64-w64-mingw32",
        condition: "defined(_WIN32) && defined(__aarch64__) && defined(NDEBUG)",
    },
];

const MSVC_CONFIGURATIONS: readonly Configuration[] = [
    {
        name: "msvc-x64",
        buildType: "RelWithDebInfo",
        triple: "x86_64-pc-windows-msvc",
        condition: "defined(_M_X64)",
    },
    {
        name: "msvc-arm64",
        buildType: "RelWithDebInfo",
        triple: "aarch64-pc-windows-msvc",
        condition: "defined(_M_ARM64)",
    },
];

function isMsvc(triple: string): boolean {
    return triple.endsWith("-windows-msvc");
}

/// The Bazel arguments building //modules:demand for a configuration with
/// its compile command, the build's events written to `events`.
export function buildArguments(configuration: Configuration, events: string): string[] {
    return [
        "build",
        `--config=${configuration.buildType}`,
        ...(configuration.triple === HOST_TRIPLE
            ? []
            : [`--platforms=@xclang//platforms:${configuration.triple}`]),
        ...(isMsvc(configuration.triple)
            ? [
                  "--config=WizMSVC",
                  `--override_module=xclang=${path.resolve(REPO_ROOT, "../xclang/packages/bazel")}`,
              ]
            : []),
        "--aspects=@compdb//:compdb.bzl%compdb",
        // demand.cpp compiled for real, as clice indexes a unit that does not
        // compile; the libraries' own sources not at all.
        "--output_groups=compdb,compilation_outputs",
        `--build_event_json_file=${events}`,
        "//modules:demand",
    ];
}

/// The compile command fragments of demand.cpp a build's events name, as
/// their URIs spell the paths.
export function compdbFragments(events: string): string[] {
    const fragments = new Set<string>();
    for (const [, fragment] of events.matchAll(
        /"uri":"file:\/\/([^"]*\/modules\/demand\.compdb\.json)"/g,
    )) {
        if (fragment !== undefined) {
            fragments.add(fragment);
        }
    }
    return [...fragments];
}

/// demand.cpp's compilation database from its fragment, which spells the
/// execution root as a placeholder inside JSON strings.
export function compileCommands(fragment: string, executionRoot: string): string {
    const escaped = executionRoot.replaceAll("\\", "\\\\");
    // A function, as a replacement string reads the `$` patterns in a path.
    return fragment.replaceAll("__COMPDB_EXECROOT__", () => escaped);
}

/// A module of `clice modularize --partition`, by the globs of its files.
export interface PartitionModule {
    name: string;
    files: string[];
    external?: boolean;
    textual?: boolean;
    provides?: string;
}

function posix(file: string): string {
    return file
        .split(path.sep)
        .join("/")
        .replace(/^[A-Z](?=:\/)/, (drive) => drive.toLowerCase());
}

function repositoryGlobs(external: string, name: string): string[] {
    const link = `${external}/${name}`;
    return [...new Set([`${link}/**`, `${posix(fs.realpathSync(link))}/**`])].sort();
}

/// The libraries' partition on this machine: Bazel's output base and the
/// repository contents cache differ by platform, so the globs come from
/// where the build put each library. The index reads the compiler's own
/// headers from clice's resource directory.
export function partition(
    outputBase: string,
    clice: string,
    triple = HOST_TRIPLE,
): { modules: PartitionModule[] } {
    const base = posix(outputBase);
    const external = `${base}/external`;
    const xclang = `${external}/xclang++xclang+xclang_*`;
    const libclang = `${external}/xclang++xclang+libclang_*`;
    const msvc = isMsvc(triple);
    const clangHeaders = msvc
        ? [libclang, posix(process.env["XCLANG_LIBCLANG_MSVC_ROOT"] ?? "")]
        : [libclang];
    const resourceDir = `${posix(path.dirname(path.dirname(clice)))}/lib/clang/**`;
    const resources = msvc
        ? [resourceDir, `${posix(path.dirname(path.dirname(fs.realpathSync(clice))))}/lib/clang/**`]
        : [resourceDir];
    const thirdParty = ["simdjson+", "kotatsu+", "croaring+", "tomlplusplus+", "lmdb+"];
    const libraries = [
        ...clangHeaders.flatMap((root) =>
            ["llvm", "llvm-c", "clang", "clang-c", "clang-tidy"].map(
                (tree) => `${root}/include/${tree}/**`,
            ),
        ),
        ...thirdParty.flatMap((name) => repositoryGlobs(external, name)),
        // On Windows Bazel copies virtual headers into its output tree.
        ...(msvc
            ? thirdParty.map(
                  (name) =>
                      `${base}/execroot/_main/bazel-out/*/bin/external/${name}/_virtual_includes/**`,
              )
            : []),
    ];
    const std = msvc
        ? [
              {
                  name: "std",
                  files: [
                      `${external}/xclang++xclang+xclang_windows_sdk_*/**/VC/Tools/MSVC/*/include/**`,
                      `${posix(process.env["XCLANG_WINDOWS_MSVC"] ?? "")}/include/**`,
                  ],
                  external: true,
              },
          ]
        : [
              { name: "libc", files: [`${xclang}/**/include/c++/v1/*.h`] },
              {
                  name: "std",
                  // <triple>/c++/v1 holds the target's __config_site.
                  files: [`${xclang}/**/include/c++/v1/**`, `${xclang}/**/include/*/c++/v1/**`],
                  external: true,
              },
          ];

    return {
        modules: [
            ...std,
            {
                name: "libc",
                files: [
                    `${xclang}/**`,
                    ...(msvc
                        ? [`${posix(process.env["XCLANG_WINDOWS_KITS"] ?? "")}/Include/**`]
                        : []),
                    `${libclang}/lib/clang/**`,
                    ...resources,
                ],
                textual: true,
                provides: "std.compat",
            },
            { name: "third_party", files: libraries },
        ],
    };
}

/// The files `<directory>/**/<tail>` matches, past no hidden entry and
/// through symbolic links: Bazel's repository contents cache makes
/// repositories of them, and node's own glob does not follow them.
function filesUnder(directory: string, tail: string): string[] {
    const found: string[] = [];
    const visit = (current: string): void => {
        for (const entry of fs.readdirSync(current, { withFileTypes: true })) {
            if (entry.name.startsWith(".")) {
                continue;
            }
            const file = path.join(current, entry.name);
            if (
                entry.isDirectory() ||
                (entry.isSymbolicLink() &&
                    fs.statSync(file, { throwIfNoEntry: false })?.isDirectory() === true)
            ) {
                visit(file);
                continue;
            }
            const relative = posix(path.relative(directory, file));
            if (relative === tail || relative.endsWith(`/${tail}`)) {
                found.push(file);
            }
        }
    };
    visit(directory);
    return found;
}

/// The directories of the target's standard library module sources in the
/// Bazel repositories.
export function stdModuleSources(outputBase: string, triple: string): string[] {
    const external = path.join(outputBase, "external");
    if (isMsvc(triple)) {
        const arch = triple.split("-")[0];
        const sources = path.join(external, `xclang++xclang+xclang_windows_sdk_${arch}`, "modules");
        return fs.existsSync(path.join(sources, "std.cppm")) ? [sources] : [];
    }

    return fs
        .readdirSync(external)
        .filter((name) => name.startsWith("xclang++xclang+xclang_"))
        .flatMap((name) => filesUnder(path.join(external, name), "share/libc++/v1/std.cppm"))
        .filter((file) => posix(file).includes(`/${triple}/`))
        .map((file) => path.dirname(file));
}

/// What `clice index --json` reports of the units that compiled with errors.
export interface IndexReport {
    compiledWithErrors: {
        unit: string;
        errors: { file: string; line: number; message: string }[];
    }[];
}

/// Each unit that compiled with errors, by its first one.
export function compileFailures(name: string, report: IndexReport): string[] {
    return report.compiledWithErrors.flatMap((unit) =>
        unit.errors
            .slice(0, 1)
            .map(
                (error) =>
                    `${name}: ${unit.unit} does not compile: ${error.file}:${error.line}: ${error.message}`,
            ),
    );
}

/// The merge file of `clice modularize merge`, beside the configurations'
/// directories.
export function mergeFile(configurations: readonly Configuration[]): string {
    return JSON.stringify(
        {
            configurations: configurations.map(({ name, condition }) => ({
                name,
                condition,
                out: name,
            })),
        },
        null,
        2,
    );
}

function fail(message: string): never {
    console.error(message);
    process.exit(1);
}

/// Runs a program to its end and returns what it printed on a piped stdout.
/// One that does not start or fails stops the script, with what it printed
/// on the streams piped.
function run(program: string, args: readonly string[], stdio: StdioOptions, cwd?: string): string {
    const result = spawnSync(program, args, { cwd, stdio, encoding: "utf8", maxBuffer: Infinity });
    const command = [program, ...args].join(" ");
    if (result.error !== undefined) {
        fail(`${command}: ${result.error.message}`);
    }
    if (result.status !== 0) {
        for (const printed of result.output) {
            if (printed !== null) {
                process.stderr.write(printed);
            }
        }
        fail(`${command} exited with ${result.status ?? result.signal ?? "no status"}`);
    }
    return result.stdout;
}

function bazel(configuration: Configuration, args: readonly string[], stdio: StdioOptions): string {
    if (process.platform === "win32") {
        const root = `${process.env["SystemDrive"] ?? "C:"}/b`;
        const workspace = createHash("sha256").update(REPO_ROOT).digest("hex").slice(0, 12);
        return run(
            "bazelisk",
            [
                `--output_user_root=${root}`,
                `--output_base=${root}/clice-gen-${workspace}-${configuration.name}`,
                ...args,
            ],
            stdio,
            REPO_ROOT,
        );
    }

    return run("npx", ["bazel", ...args], stdio, REPO_ROOT);
}

// Older clice binaries can generate a wrapper for MSVC by reading the
// Microsoft STL exports in the same form as the libc++ export lists.
function msvcStdSources(sources: string, work: string): string {
    const root = path.join(work, "std-sources");
    const compat = path.join(root, "std.compat");
    fs.mkdirSync(compat, { recursive: true });
    fs.copyFileSync(path.join(sources, "std.cppm"), path.join(root, "std.cppm"));
    fs.copyFileSync(path.join(sources, "std.compat.cppm"), path.join(root, "std.compat.cppm"));

    const source = fs.readFileSync(path.join(sources, "std.compat.cppm"), "utf8");
    const exports = Array.from(
        source.matchAll(/^export using [\w:]+::(\w+);/gm),
        ([, name]) => `using ::${name};`,
    );
    fs.writeFileSync(path.join(compat, "exports.inc"), exports.join("\n") + "\n");
    return root;
}

function generate(configuration: Configuration, clice: string): void {
    const { name, triple } = configuration;
    // A configuration's directory exists only after its last generation
    // went through: merge takes whatever is there.
    const out = path.join(OUT, name);
    const work = path.join(OUT, `${name}.index`);
    fs.rmSync(out, { recursive: true, force: true });
    fs.rmSync(work, { recursive: true, force: true });
    fs.mkdirSync(work, { recursive: true });
    const events = path.join(work, "events.json");
    bazel(configuration, buildArguments(configuration, events), "inherit");
    const executionRoot = bazel(configuration, ["info", "execution_root"], "pipe").trim();
    const outputBase = bazel(configuration, ["info", "output_base"], "pipe").trim();
    const fragments = compdbFragments(fs.readFileSync(events, "utf8"));
    const [fragment] = fragments;
    if (fragment === undefined || fragments.length > 1) {
        fail(`${name}: the compile command of //modules:demand: ${JSON.stringify(fragments)}`);
    }
    fs.writeFileSync(
        path.join(work, "compile_commands.json"),
        compileCommands(
            fs.readFileSync(fileURLToPath(`file://${fragment}`), "utf8"),
            executionRoot,
        ),
    );
    fs.writeFileSync(
        path.join(work, "clice.toml"),
        '[[rules]]\ncompile_commands = ["compile_commands.json"]\n',
    );
    fs.writeFileSync(
        path.join(work, "partition.json"),
        JSON.stringify(partition(outputBase, clice, triple), null, 2),
    );
    const sources = stdModuleSources(outputBase, triple);
    const [std] = sources;
    if (std === undefined || sources.length > 1) {
        fail(`${name}: standard library module sources for ${triple}: ${JSON.stringify(sources)}`);
    }

    const report = JSON.parse(
        run(clice, ["index", "--workspace", work, "--json"], ["inherit", "pipe", "inherit"]),
    ) as IndexReport;
    // A unit that does not compile leaves out of the modules what it fails
    // to declare (a clice without its resource headers fails them all).
    const failures = compileFailures(name, report);
    if (failures.length > 0) {
        fail(failures.join("\n"));
    }
    const plan = JSON.parse(
        run(
            clice,
            [
                "modularize",
                "--workspace",
                work,
                "--scope",
                isMsvc(triple) ? "**" : "/**",
                "--partition",
                path.join(work, "partition.json"),
                "--std",
                isMsvc(triple) ? msvcStdSources(std, work) : std,
                "--out",
                path.join(work, "wrapping"),
                "--no-mirrors",
            ],
            "pipe",
        ),
    ) as { wrapping: { warnings: string[] } };
    // A header the partition leaves to the program, or modules sharing a
    // TU-local entity: the partition needs fixing.
    const { warnings } = plan.wrapping;
    if (warnings.length > 0) {
        fail(warnings.map((warning) => `${name}: ${warning}`).join("\n"));
    }
    const wrapping = path.join(work, "wrapping");
    if (isMsvc(triple)) {
        // Clang needs textual Microsoft STL headers before it imports std.compat.
        const unit = path.join(wrapping, "third_party.cppm");
        const text = fs.readFileSync(unit, "utf8");
        const before = "import std.compat;\n";
        const declaration = "export module third_party;\n";
        const fragment = text.replace(before, "");
        if (fragment === text || !fragment.includes(declaration)) {
            fail(`${name}: unexpected third_party module layout`);
        }

        const ordered = fragment.replace(declaration, `${before}\n${declaration}`);
        fs.writeFileSync(unit, ordered);
    }

    fs.renameSync(wrapping, out);
}

function merge(clice: string): void {
    const missing = CONFIGURATIONS.filter(
        ({ name }) =>
            fs.statSync(path.join(OUT, name), { throwIfNoEntry: false })?.isDirectory() !== true,
    ).map(({ name }) => name);
    if (missing.length > 0) {
        fail(`not generated: ${missing.join(", ")}`);
    }
    const file = path.join(OUT, "merge.json");
    fs.writeFileSync(file, mergeFile(CONFIGURATIONS));
    run(
        clice,
        ["modularize", "merge", file, "--out", path.join(REPO_ROOT, "modules"), "--no-mirrors"],
        ["inherit", "pipe", "inherit"],
    );
}

/// Publish a single MSVC configuration beside its generated headers.
export function publishMsvc(wrapping: string, out: string): void {
    const manifest = ".modularize";
    const generated = fs.readFileSync(path.join(wrapping, manifest), "utf8");
    const files = new Set(generated.split(/\r?\n/).filter(Boolean));
    const fileName = /^[\w-][\w.-]*\.(?:h|cppm)$/;
    for (const file of files) {
        if (!fileName.test(file)) {
            fail(`unexpected MSVC module output: ${file}`);
        }
    }

    fs.mkdirSync(out, { recursive: true });
    const publishedManifest = path.join(out, manifest);
    const previous = fs.existsSync(publishedManifest)
        ? fs.readFileSync(publishedManifest, "utf8")
        : "";
    const legacy = path.basename(out);
    const legacyDirectory = path.join(out, legacy);
    const hasLegacyDirectory = fs
        .lstatSync(legacyDirectory, { throwIfNoEntry: false })
        ?.isDirectory();
    const legacyPrefix = `${legacy}/`;

    for (const file of files) {
        const content = fs.readFileSync(path.join(wrapping, file));
        const destination = path.join(out, file);
        if (!fs.existsSync(destination) || !content.equals(fs.readFileSync(destination))) {
            fs.writeFileSync(destination, content);
        }
    }

    for (const file of previous.split(/\r?\n/)) {
        const local =
            hasLegacyDirectory && file.startsWith(legacyPrefix)
                ? file.slice(legacyPrefix.length)
                : file;
        if (fileName.test(local) && !files.has(file)) {
            fs.rmSync(path.join(out, file), { force: true });
        }
    }
    if (hasLegacyDirectory && fs.readdirSync(legacyDirectory).length === 0) {
        fs.rmdirSync(legacyDirectory);
    }
    if (generated !== previous) {
        fs.writeFileSync(publishedManifest, generated);
    }
}

const USAGE =
    "usage: node tools/modules/modules.ts [--clice <path>] generate [<configuration>...]\n" +
    "       node tools/modules/modules.ts [--clice <path>] merge";

function usageError(message: string): never {
    console.error(`${USAGE}\nerror: ${message}`);
    process.exit(2);
}

function parseCommandLine() {
    try {
        return parseArgs({
            options: {
                clice: { type: "string" },
                help: { type: "boolean", short: "h" },
            },
            allowPositionals: true,
        });
    } catch (error) {
        usageError(error instanceof Error ? error.message : String(error));
    }
}

function main(): void {
    const { values, positionals } = parseCommandLine();
    const configurations = [...CONFIGURATIONS, ...MSVC_CONFIGURATIONS];
    const names = configurations.map(({ name }) => name).join(", ");
    if (values.help === true) {
        console.log(`${USAGE}\n\nconfigurations: ${names}`);
        return;
    }
    const clice = path.resolve(
        values.clice ??
            path.join(
                REPO_ROOT,
                `build/RelWithDebInfo/bin/bin/clice${process.platform === "win32" ? ".exe" : ""}`,
            ),
    );
    const [command, ...rest] = positionals;
    if (command === "generate") {
        const chosen = rest.map(
            (name) =>
                configurations.find((each) => each.name === name) ??
                usageError(`invalid configuration: ${name} (choose from ${names})`),
        );
        // The generation build redirects the workspace's Bazel links.
        const generator = process.platform === "win32" ? fs.realpathSync(clice) : clice;
        for (const configuration of chosen.length === 0 ? CONFIGURATIONS : chosen) {
            const msvc = isMsvc(configuration.triple);
            if (
                msvc
                    ? process.platform !== "win32"
                    : process.platform !== "linux" || os.machine() !== "x86_64"
            ) {
                fail(`${configuration.name} generates on ${msvc ? "Windows" : "x64 Linux"}`);
            }

            if (msvc) {
                for (const name of [
                    "XCLANG_LIBCLANG_MSVC_ROOT",
                    "XCLANG_WINDOWS_MSVC",
                    "XCLANG_WINDOWS_KITS",
                    "XCLANG_WINDOWS_KITS_VERSION",
                ]) {
                    if (!process.env[name]) {
                        fail(`${configuration.name} requires ${name}`);
                    }
                }
            }

            generate(configuration, generator);
            if (msvc) {
                publishMsvc(
                    path.join(OUT, configuration.name),
                    path.join(REPO_ROOT, "modules", configuration.name),
                );
            }
        }
    } else if (command === "merge" && rest.length === 0) {
        merge(clice);
    } else if (command === "merge") {
        usageError(`unrecognized arguments: ${rest.join(" ")}`);
    } else {
        usageError(
            command === undefined
                ? "a command is required: generate or merge"
                : `invalid command: ${command}`,
        );
    }
}

if (import.meta.main) {
    main();
}
