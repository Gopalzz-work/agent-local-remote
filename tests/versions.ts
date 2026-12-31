// The programs with other versions, from the same source: see tests/CMakeLists.txt.
import { appendFileSync, copyFileSync, mkdirSync } from "node:fs";
import { basename, dirname, join } from "node:path";
import { program } from "./rig";

export const OLD = "0.1.0";
export const NEXT = "900.0.0";
/** It does not support a Controller with the version OLD. */
export const STRICT = "901.0.0";
/** "broken" has the version NEXT, but it does not work. */
export type Kind = "next" | "strict" | "broken";

export const exe = (name: string) => basename(program(name));
export const system = process.platform === "win32" ? "windows-x64" : process.arch === "arm64" ? "linux-arm64" : "linux-x64";
/** The setup script. A copy of it is beside an installed program. */
export const script = process.platform === "win32" ? "setup.ps1" : "setup.sh";
export const versionFile = (kind: Kind, name: string) => join(dirname(program("alr")), "versions", kind, exe(name));

/** Makes a folder in <root> with alr of one version and the Setup Kit with <target>. Returns the program alr. */
export function controller(root: string, kind: "next" | "strict", target: Kind = kind) {
  const folder = join(root, `${kind} ${target}`);
  mkdirSync(join(folder, "kit", system), { recursive: true });
  for (const name of ["alr", "alr-broker"]) copyFileSync(versionFile(kind, name), join(folder, exe(name)));
  copyFileSync(versionFile(target, "alr-target"), join(folder, "kit", system, exe("alr-target")));
  // Each setup script is different, so that a test can see which one is installed.
  copyFileSync(join(import.meta.dir, "../kit", script), join(folder, "kit", script));
  appendFileSync(join(folder, "kit", script), `# ${target}\n`);
  return join(folder, exe("alr"));
}
