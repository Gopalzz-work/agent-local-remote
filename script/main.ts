// "alr script" starts this program with Bun: main.ts <state folder> <version of alr> [<target>]. The Script is the standard input.
import { randomUUID } from "node:crypto";
import { rmSync, writeFileSync, writeSync } from "node:fs";
import { join, resolve } from "node:path";
import { AlrError, siteOf } from "./errors";
import { setRelease, setStateFolder } from "./state";
import { knownTargets, makeTarget, withoutTarget } from "./target";
import { ShellError } from "./command";

const [folder, version, targetName] = process.argv.slice(2);
if (!folder || !version) throw new Error("Start a Script with \"alr script\".");
setStateFolder(folder);
setRelease(version);

const source = await Bun.stdin.text();
// A name that no other file has. The lines of a stack are then easy to find.
const name = "script-" + randomUUID() + ".ts";
const path = join(folder, "script", name);

type Position = { line: number; column: number };

function positionIn(stack: string): Position | undefined {
  const at = stack.indexOf(name);
  const match = at < 0 ? null : /^:(\d+)(?::(\d+))?/.exec(stack.slice(at + name.length));
  return match ? { line: Number(match[1]), column: Number(match[2] ?? 1) } : undefined;
}

function positionOf(error: unknown): Position | undefined {
  if (typeof error !== "object" || error === null) return undefined;
  // A syntax error and a missing module have a position and no stack.
  const position: unknown = Reflect.get(error, "position");
  if (typeof position === "object" && position !== null) {
    const line: unknown = Reflect.get(position, "line");
    const column: unknown = Reflect.get(position, "column");
    if (typeof line === "number" && typeof column === "number" && line > 0) return { line, column };
  }
  // Bun gives no position for a module that is missing. The import has its name in quotes.
  const module: unknown = Reflect.get(error, "specifier");
  if (typeof module === "string") {
    const line = source.split("\n").findIndex((one) => ["'", '"', "`"].some((quote) => one.includes(quote + module + quote)));
    if (line >= 0) return { line: line + 1, column: 1 };
  }
  if (!(error instanceof Error)) return undefined;
  return positionIn(error.stack ?? "") ?? positionIn(siteOf(error));
}

function describe(error: unknown) {
  if (!(error instanceof Error)) {
    const message: unknown = typeof error === "object" && error !== null ? Reflect.get(error, "message") : undefined;
    return typeof message === "string" ? message : typeof error === "string" ? error : Bun.inspect(error);
  }
  const known = error instanceof AlrError || error instanceof ShellError
    || ["Error", "ResolveMessage", "BuildMessage"].includes(error.name);
  return (known ? "" : error.name + ": ") + error.message;
}

function report(error: unknown) {
  const all: unknown[] = error instanceof AggregateError && error.errors.length > 0 ? error.errors : [error];
  const text = all.map((one) => {
    const position = positionOf(one);
    const line = position ? source.split(/\r?\n/)[position.line - 1]?.trim() ?? "" : "";
    return "error: " + describe(one).replaceAll(path, "the Script")
      + (position ? "\n  at line " + position.line + " of the Script: " + line.slice(0, 200) : "") + "\n";
  }).join("");
  // process.exit does not wait for process.stderr.
  const bytes = Buffer.from(text);
  for (let at = 0; at < bytes.length;) at += writeSync(2, bytes, at);
}

function stop(error: unknown): never {
  report(error);
  process.exit(1);
}

if (source.trim() === "") stop(new AlrError("The Script is empty. Send it on the standard input."));
process.on("uncaughtException", stop);
process.on("unhandledRejection", stop);

// The Script is a file, so that import, await and the numbers of the lines work as in each other program. It can
// have a secret in it, so its folder is private and the file goes away at the end.
process.on("exit", () => rmSync(path, { force: true }));
writeFileSync(path, source, { mode: 0o600, flag: "wx" });
// A relative import starts at the current folder, not at the folder of that file.
Bun.plugin({
  name: "alr",
  setup(build) {
    build.onResolve({ filter: /^\.\.?[\\/]/ }, ({ path: wanted, importer }) => {
      if (!importer.endsWith(name)) return undefined;
      try {
        return { path: Bun.resolveSync(resolve(wanted), process.cwd()) };
      } catch {
        return undefined; // Bun then reports it with the line of the import.
      }
    });
  },
});

const selected = targetName === undefined ? withoutTarget() : makeTarget(targetName);
Object.assign(globalThis, selected, { target: makeTarget, targets: knownTargets, name: undefined });

try {
  await import(path);
} catch (error) {
  stop(error);
}
