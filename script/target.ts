// Everything that a Script can do on one Target. To add a function:
// 1. describe it in alr.d.ts, 2. write it in files.ts, jobs.ts, system.ts or a new file, 3. add it to makeTarget.
// main.ts then makes it a global name too.
import { readAlr, request, Status } from "./broker";
import { Command, type Settings } from "./command";
import { AlrError, callSite, traced } from "./errors";
import { makeFiles, Operation } from "./files";
import { makeJobs, readRecord } from "./jobs";
import { makeSystem } from "./system";
import type { ShellKind } from "./quote";
import type { AlrKnownTarget, AlrShell, AlrTarget } from "./alr";

/** Only Linux has the path "/". On Windows it is not a full path, and that error comes before any work. */
async function findShell(target: string): Promise<ShellKind> {
  try {
    await request({ target, operation: Operation.list, arguments: Buffer.from("/") });
    return "posix";
  } catch (error) {
    if (error instanceof AlrError && error.status === Status.badRequest) return "powershell";
    throw error;
  }
}

const targets = new Map<string, AlrTarget>();

export function makeTarget(name: string): AlrTarget {
  if (typeof name !== "string" || name === "") throw new TypeError("target needs the address or the name of a Target.");
  const known = targets.get(name);
  if (known) return known;

  const { job, jobs, startJob } = makeJobs(name);
  let shell: Promise<ShellKind> | undefined;
  const host = {
    name, startJob, job, readRecord,
    shell: () => {
      const waiting = (shell ??= findShell(name));
      waiting.catch(() => (shell = undefined)); // The caller gets the error. The next command tries again.
      return waiting;
    },
  };
  const settings: Settings = { env: {}, root: false, throws: true };
  const run = (strings: TemplateStringsArray, ...values: unknown[]) => {
    if (!Array.isArray(strings) || !("raw" in strings)) throw new TypeError("Use $ with a template: $`command`.");
    return new Command(host, { kind: "template", raw: strings.raw, values }, settings);
  };
  const $: AlrShell = Object.assign(run, {
    cwd: (folder?: string) => {
      if (folder === undefined) delete settings.cwd;
      else settings.cwd = folder;
      return $;
    },
    env: (variables?: Record<string, string | undefined>) => {
      settings.env = { ...variables };
      return $;
    },
    nothrow: () => $.throws(false),
    throws: (value: boolean) => {
      settings.throws = value;
      return $;
    },
  });
  const made: AlrTarget = {
    name, $, job, jobs, ...makeFiles(name), ...makeSystem(name),
    exec(program, args = []) {
      if (typeof program !== "string" || !Array.isArray(args)) throw new TypeError("Use exec(program, [arguments]).");
      return new Command(host, { kind: "program", program, arguments: args.map(String) }, settings);
    },
  };
  targets.set(name, made);
  return made;
}

/** The list of "alr targets". Its lines have a name, an address and the start of the key, with "-" for no value. */
export function knownTargets(): Promise<AlrKnownTarget[]> {
  return traced(callSite(), async () => (await readAlr(["targets"])).split("\n").flatMap((line) => {
    const [name, address, key] = line.split("\t");
    if (name === undefined || address === undefined || key === undefined) return [];
    return [{ name: name === "-" ? null : name, address: address === "-" ? null : address, key }];
  }));
}

/** The same names for a Script that did not select a Target. */
export function withoutTarget(): Omit<AlrTarget, "name"> {
  const { name: _, ...names } = makeTarget("-");
  const fail = () => {
    throw new AlrError("No Target is selected. Use \"alr script <target>\", or target(\"<target>\") in the Script.");
  };
  for (const key of Object.keys(names)) Reflect.set(names, key, fail);
  return names;
}
