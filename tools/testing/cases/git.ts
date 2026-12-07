import { execFileSync } from "node:child_process";
import path from "node:path";

export function gitRuntime(): string {
    const shell = execFileSync("git", ["var", "GIT_SHELL_PATH"], { encoding: "utf8" }).trim();
    return path.dirname(path.normalize(shell));
}
