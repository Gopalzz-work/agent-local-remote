// Starts the real programs with their own state folders and ports. Each test file uses it.
import { mkdtempSync, readdirSync, readFileSync, readlinkSync, rmSync, writeFileSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { isAbsolute, join, resolve } from "node:path";

const bin = process.env.ALR_BIN;
if (!bin) throw new Error("ALR_BIN must be the folder with the programs.");
export const program = (name: string) => join(resolve(bin), process.platform === "win32" ? `${name}.exe` : name);

export type Result = { code: number | null; out: string; err: string };

/** Runs one program to its end. <name> can be a full path. The time limit finds a program that keeps the output open. */
export async function run(
  name: string, args: string[], env: Record<string, string> = {}, input?: string | Uint8Array,
): Promise<Result> {
  const child = Bun.spawn([isAbsolute(name) ? name : program(name), ...args], {
    env: { ...process.env, ...env }, stdin: input === undefined ? "ignore" : new Blob([input as BlobPart]),
    stdout: "pipe", stderr: "pipe", timeout: 60_000,
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  return { code, out, err };
}

async function key(name: string, args: string[], env: Record<string, string>) {
  const result = await run(name, args, env);
  if (!/^[0-9a-f]{64}\n$/.test(result.out)) throw new Error(`No key: ${JSON.stringify(result)}`);
  return result.out;
}

/** Windows can keep a file of a process for a short time after its end. */
async function removeFolder(path: string) {
  for (let tries = 20; ; tries--) {
    try {
      return rmSync(path, { recursive: true });
    } catch (error) {
      if (tries === 0) throw error;
      await Bun.sleep(100);
    }
  }
}

/** Windows writes the ID of the built-in Administrator as LA in a list of rights. This gives the ID again. */
export const withoutAlias = (rights: string, user: string) =>
  user.endsWith("-500") ? rights.replaceAll(/(?<=O:|;)LA(?=D:|\))/g, user) : rights;

/** The files in <folder> that are not complete. On Linux, such a file has no name, so only its process knows it. */
export function unfinished(folder: string): string[] {
  const names = readdirSync(folder).filter((name) => name.startsWith(".alr-"));
  if (process.platform === "win32") return names;
  for (const id of readdirSync("/proc").filter((name) => /^\d+$/.test(name))) {
    try {
      for (const file of readdirSync(`/proc/${id}/fd`)) {
        const path = readlinkSync(`/proc/${id}/fd/${file}`);
        if (path.startsWith(folder + "/#") && path.endsWith(" (deleted)")) names.push(path);
      }
    } catch { /* A process of another user, or it ended. */ }
  }
  return names;
}

/** One Controller and one Target on this PC, with test keys. */
export class Rig {
  readonly root = mkdtempSync(join(tmpdir(), "alr \u03a9-"));
  readonly controller = join(this.root, "controller");
  readonly target = join(this.root, "target");
  readonly env: Record<string, string> = { ALR_STATE_DIR: this.controller };
  /** Added to the environment of the Target Tool. */
  targetEnv: Record<string, string> = {};
  /** Words before the program, for example sudo. It then has its own process group, so that sudo sends
   * the signal of stopTarget to the program. */
  targetPrefix: string[] = [];
  /** The program files. update.test.ts changes them. */
  cli = program("alr");
  targetProgram = program("alr-target");
  port = 0;
  /** Another address than this one can open a firewall question on Windows. */
  readonly listen = "127.0.0.1";
  #process?: Bun.Subprocess<"ignore", "pipe", "inherit">;

  /** trust: false leaves both lists empty. */
  static async start({ trust = true, env = {} as Record<string, string> } = {}) {
    const rig = new Rig();
    Object.assign(rig.env, env);
    const controllerKey = await key("alr-broker", ["key"], rig.env);
    const targetKey = await key("alr-target", ["key", "--state", rig.target], {});
    if (trust) {
      writeFileSync(join(rig.controller, "trusted_targets"), targetKey);
      writeFileSync(join(rig.target, "trusted_controllers"), controllerKey);
    }
    await rig.startTarget();
    return rig;
  }

  get address() {
    return `127.0.0.1:${this.port}`;
  }

  get targetCommand() {
    return [this.targetProgram, "run", "--state", this.target, "--address", this.listen, "--port", String(this.port)];
  }

  get endpoint() {
    return readFileSync(join(this.controller, "broker.endpoint"), "utf8");
  }

  get brokerRuns() {
    return existsSync(join(this.controller, "broker.endpoint"));
  }

  alr(...args: string[]) {
    return run(this.cli, args, this.env);
  }

  /** alr with a standard input. */
  alrInput(input: string | Uint8Array, ...args: string[]) {
    return run(this.cli, args, this.env, input);
  }

  /** Starts alr with pipes and does not wait. */
  open(...args: string[]) {
    return Bun.spawn([this.cli, ...args], {
      env: { ...process.env, ...this.env }, stdin: "pipe", stdout: "pipe", stderr: "pipe",
    });
  }

  /** Starts alr and does not wait. */
  start(...args: string[]) {
    return Bun.spawn([this.cli, ...args], {
      env: { ...process.env, ...this.env }, stdin: "ignore", stdout: "ignore", stderr: "ignore",
    });
  }

  async startTarget() {
    this.#process = Bun.spawn(
      [...this.targetPrefix, ...this.targetCommand],
      {
        env: { ...process.env, ...this.targetEnv }, stdin: "ignore", stdout: "pipe", stderr: "inherit",
        detached: this.targetPrefix.length > 0,
      },
    );
    let text = "";
    for await (const part of this.#process.stdout) {
      text += new TextDecoder().decode(part);
      if (text.includes("\n")) break;
    }
    const match = /^ready on port (\d+)\n$/.exec(text);
    if (!match) throw new Error(`The Target Tool did not start: ${text}`);
    this.port = Number(match[1]);
  }

  get targetProcess() {
    return this.#process!.pid;
  }

  /** The process for the operations on files, if one runs. */
  async filesProcess() {
    if (process.platform === "win32") {
      const script = `(Get-CimInstance Win32_Process -Filter "ParentProcessId=${this.targetProcess}" | Where-Object { $_.CommandLine -match ' files$' }).ProcessId`;
      const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script], {
        // PowerShell 7 sets this path, and Windows PowerShell cannot load its modules with it.
        env: { ...process.env, PSModulePath: undefined }, stdin: "ignore", stdout: "pipe", stderr: "inherit",
      });
      return Number((await new Response(child.stdout).text()).trim()) || undefined;
    }
    const found = readdirSync("/proc").filter((name) => /^\d+$/.test(name)).find((name) => {
      try {
        const parent = /^PPid:\s*(\d+)$/m.exec(readFileSync("/proc/" + name + "/status", "utf8"))![1];
        return Number(parent) === this.targetProcess && readFileSync("/proc/" + name + "/cmdline", "utf8") === "alr-target\0files\0";
      } catch { return false; }
    });
    return found === undefined ? undefined : Number(found);
  }

  async stopTarget() {
    this.#process?.kill();
    await this.#process?.exited;
  }

  /** Stops everything. The Broker must have no error message. */
  async stop() {
    const stopped = await this.alr("stop");
    await this.stopTarget();
    const log = join(this.controller, "broker-error.log");
    const errors = existsSync(log) ? readFileSync(log, "utf8") : "";
    await removeFolder(this.root);
    if (stopped.code !== 0 || errors) throw new Error(`Broker: ${JSON.stringify(stopped)} ${errors}`);
  }
}

/** A TCP connection point between the Broker and a Target. It counts and can block the traffic. */
export class Gate {
  connections = 0;
  /** Encrypted bytes in both directions. */
  bytes = 0;
  #blocked = false;
  #waiting: (() => void)[] = [];
  #listener: ReturnType<typeof Bun.listen>;

  constructor(targetPort: number) {
    const gate = this;
    type Side = { other?: Bun.Socket<Side>; queue: Uint8Array[]; early: Uint8Array[] };
    const forward = (socket: Bun.Socket<Side>, bytes: Uint8Array) => {
      gate.bytes += bytes.length;
      whenOpen(() => {
        const other = socket.data.other;
        if (!other) return void socket.data.early.push(bytes);
        other.data.queue.push(bytes);
        flush(other);
      });
    };
    const whenOpen = (action: () => void) => {
      if (gate.#blocked) gate.#waiting.push(action);
      else action();
    };
    const flush = (socket: Bun.Socket<Side>) => {
      const queue = socket.data.queue;
      while (queue[0]) {
        const sent = Math.max(0, socket.write(queue[0]));
        if (sent < queue[0].length) {
          queue[0] = queue[0].subarray(sent);
          return;
        }
        queue.shift();
      }
    };
    const events = {
      data: (socket: Bun.Socket<Side>, bytes: Buffer) => forward(socket, new Uint8Array(bytes)),
      drain: flush,
      close: (socket: Bun.Socket<Side>) => whenOpen(() => void socket.data.other?.end()),
      error: () => {},
    };
    this.#listener = Bun.listen<Side>({
      hostname: "127.0.0.1", port: 0,
      socket: {
        ...events,
        open(socket) {
          gate.connections++;
          socket.data = { queue: [], early: [] };
          void Bun.connect<Side>({
            hostname: "127.0.0.1", port: targetPort, data: { queue: [], early: [], other: socket },
            socket: {
              ...events,
              open(target) {
                socket.data.other = target;
                target.data.queue.push(...socket.data.early);
                flush(target);
              },
            },
          }).catch(() => socket.end());
        },
      },
    }) as never;
  }

  get address() {
    return `127.0.0.1:${this.#listener.port}`;
  }

  block() {
    this.#blocked = true;
  }

  unblock() {
    this.#blocked = false;
    for (const send of this.#waiting.splice(0)) send();
  }

  close() {
    this.#listener.stop(true);
  }
}
