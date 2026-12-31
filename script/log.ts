// The operation log of the Controller, in the same format as src/cli/log.c. An alr command makes the folder and
// deletes old files. The new file of a day gets the private rights of the folder on Windows.
import { appendFileSync } from "node:fs";
import { join } from "node:path";
import { stateFolder } from "./state";

let warned = false;

function writeLine(target: string, command: string, state: string) {
  const time = new Date().toISOString().replace(/\.\d+Z$/, "Z");
  const name = /^[A-Za-z0-9.:[\]%_-]{1,127}$/.test(target) ? target : "?";
  try {
    appendFileSync(join(stateFolder(), "log", time.slice(0, 10) + ".log"),
      [time, process.pid, name, command, state].join("\t") + "\n", { mode: 0o600 });
  } catch {
    if (!warned) console.error("warning: The log cannot be written.");
    warned = true;
  }
}

/** Writes one line before and one line after an operation. <code> gives the exit code of a good result. */
export async function logged<T>(
  target: string, command: string, work: () => Promise<T>, code: (result: T) => number = () => 0,
): Promise<T> {
  writeLine(target, command, "started");
  let end = 255;
  try {
    const result = await work();
    end = code(result);
    return result;
  } finally {
    writeLine(target, command, String(end));
  }
}
