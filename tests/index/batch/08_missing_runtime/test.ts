import * as fs from "node:fs";
import * as path from "node:path";
import { gitRuntime, test } from "@clice/tools/testing";

const PATH = Object.keys(process.env).find((name) => name.toUpperCase() === "PATH") ?? "PATH";

// The compiler cannot start, its runtime missing from PATH: the error says
// to put it there.
test(
    {
        except: { linux: "only Windows loads a DLL from PATH", darwin: "no DLLs there" },
    },
    async (t) => {
        const gcc = path.join(t.root, "gcc.exe");
        // Git for Windows' env.exe needs msys-2.0.dll beside it or on PATH.
        fs.copyFileSync(path.join(gitRuntime(), "env.exe"), gcc);
        const entry = { directory: t.root, file: "main.cpp", arguments: [gcc, "-c", "main.cpp"] };
        t.disk.write("compile_commands.json", JSON.stringify([entry], null, 2));
        const runtimeless = (process.env[PATH] ?? "")
            .split(path.delimiter)
            .filter((dir) => !fs.existsSync(path.join(dir, "msys-2.0.dll")));
        await t.cli("index", { env: { [PATH]: runtimeless.join(path.delimiter) } });
    },
);
