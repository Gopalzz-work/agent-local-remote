// The commands: $ and exec.
import { hostname } from "node:os";
import { request, type Chunk } from "./broker";
import { AlrError, callSite, traced } from "./errors";
import { logged } from "./log";
import { compose, shellKind, type ShellKind } from "./quote";
import type { AlrShellOutput, AlrCommand, AlrData, AlrJob, AlrLongCommandError } from "./alr";

const RUN = 10;
const Tag = { command: 1, argument: 2, shell: 3, folder: 4, environment: 5, limit: 6, controller: 7, root: 16 } as const;
const RECORD = 0;
const STDERR = 2;
/** The status of a command that runs longer than its limit. */
const BECAME_JOB = 13;
const MAX_LIMIT_SECONDS = 4_000_000;

export type Settings = {
  cwd?: string;
  env: Record<string, string | undefined>;
  shell?: string;
  root: boolean;
  throws: boolean;
};

export type Source =
  | { kind: "template"; raw: readonly string[]; values: readonly unknown[] }
  | { kind: "program"; program: string; arguments: readonly string[] };

/** What a command needs from its Target. */
export type Host = {
  name: string;
  /** The default shell of the Target. */
  shell: () => Promise<ShellKind>;
  startJob: (fields: Uint8Array) => Promise<AlrJob>;
  job: (number: number) => AlrJob;
  readRecord: (data: Uint8Array) => { number: number; position: number; notPossible: number };
};

/** The same text as in src/cli/cmd_run.c. The reasons are in src/common/job.h. */
const HAS_INPUT = 2;
const refusal = (reason: number) =>
  "note: The command runs longer than its limit, but it cannot become a Job, because "
  + (reason === HAS_INPUT ? "its input continues" : "too many Jobs run on the Target")
  + ". It stops if alr or the connection stops. It becomes a Job when "
  + (reason === HAS_INPUT ? "its input ends or stops for 5 s" : "another Job ends") + ".\n";

/** The command did not end in its limit. It continues as a Job. */
export class LongCommandError extends AlrError implements AlrLongCommandError {
  override name = "LongCommandError";
  constructor(message: string, readonly job: AlrJob, readonly position: number, readonly stdout: Buffer, readonly stderr: Buffer) {
    super(message, BECAME_JOB);
  }
}

export class ShellError extends Error implements AlrShellOutput {
  override name = "ShellError";
  readonly exitCode: number;
  readonly stdout: Buffer;
  readonly stderr: Buffer;
  constructor(output: Output, showError: boolean) {
    const text = output.stderr.toString("utf8").trim();
    super("The command returned exit code " + output.exitCode + "." + (showError && text ? "\n" + text.slice(-2000) : ""));
    this.exitCode = output.exitCode;
    this.stdout = output.stdout;
    this.stderr = output.stderr;
  }
  text = () => this.stdout.toString("utf8");
  json = (): unknown => JSON.parse(this.text());
  bytes = () => new Uint8Array(this.stdout);
  arrayBuffer = () => this.bytes().buffer;
  blob = () => new Blob([this.bytes()]);
}

export class Output implements AlrShellOutput {
  constructor(readonly exitCode: number, readonly stdout: Buffer, readonly stderr: Buffer) {}
  text() {
    return this.stdout.toString("utf8");
  }
  json(): unknown {
    return JSON.parse(this.text());
  }
  bytes() {
    return new Uint8Array(this.stdout);
  }
  arrayBuffer() {
    return this.bytes().buffer;
  }
  blob() {
    return new Blob([this.bytes()]);
  }
  toString() {
    return this.text();
  }
}

export async function* chunksOf(data: AlrData, channel = 0): AsyncGenerator<Chunk> {
  if (typeof data === "string") yield { channel, data: Buffer.from(data) };
  else if (data instanceof Blob) {
    for await (const part of data.stream()) yield { channel, data: part };
  } else if (data instanceof ArrayBuffer) yield { channel, data: new Uint8Array(data) };
  else if (ArrayBuffer.isView(data)) yield { channel, data: new Uint8Array(data.buffer, data.byteOffset, data.byteLength) };
  else throw new TypeError("The data must be a string, bytes or a Blob, for example Bun.file(path).");
}

function field(tag: number, value: string) {
  const bytes = Buffer.from(value);
  if (value.includes("\0")) throw new TypeError("A command cannot contain a null character.");
  if (bytes.length > 0xffff) throw new AlrError("The command is too long. Use write() and run the file, or .stdin().");
  return Buffer.concat([Buffer.from([tag, bytes.length >> 8, bytes.length & 0xff]), bytes]);
}

const splitLines = (text: string) => {
  const lines = text.split(/\r?\n/);
  if (lines.at(-1) === "") lines.pop();
  return lines;
};

/** It starts when somebody waits for it, as in Bun. So the methods can change it before that. */
export class Command implements AlrCommand {
  readonly #host: Host;
  readonly #source: Source;
  readonly #settings: Settings;
  readonly #site = callSite();
  #quiet = false;
  #input?: AlrData;
  #limit?: number;
  #running?: Promise<Output>;

  constructor(host: Host, source: Source, settings: Settings) {
    this.#host = host;
    this.#source = source;
    this.#settings = { ...settings, env: { ...settings.env } };
  }

  readonly [Symbol.toStringTag] = "AlrCommand";

  #change(change: () => void) {
    if (this.#running) throw new Error("The command already runs. Call this method before await.");
    change();
    return this;
  }
  cwd(folder: string) {
    return this.#change(() => (this.#settings.cwd = folder));
  }
  env(variables: Record<string, string | undefined>) {
    return this.#change(() => Object.assign(this.#settings.env, variables));
  }
  shell(shell: string) {
    if (this.#source.kind === "program") throw new TypeError("exec uses no shell.");
    return this.#change(() => (this.#settings.shell = shell));
  }
  root() {
    return this.#change(() => (this.#settings.root = true));
  }
  stdin(data: AlrData) {
    return this.#change(() => (this.#input = data));
  }
  limit(seconds: number) {
    if (!Number.isInteger(seconds) || seconds < 1 || seconds > MAX_LIMIT_SECONDS) {
      throw new TypeError("The limit is a number of seconds from 1 to " + MAX_LIMIT_SECONDS + ".");
    }
    return this.#change(() => (this.#limit = seconds));
  }
  quiet() {
    return this.#change(() => (this.#quiet = true));
  }
  nothrow() {
    return this.throws(false);
  }
  throws(value: boolean) {
    return this.#change(() => (this.#settings.throws = value));
  }

  async #fields() {
    const { cwd, env, shell, root } = this.#settings;
    const fields: Buffer[] = [];
    if (shell !== undefined) fields.push(field(Tag.shell, shell));
    if (cwd !== undefined) fields.push(field(Tag.folder, cwd));
    if (root) fields.push(field(Tag.root, ""));
    for (const [name, value] of Object.entries(env)) {
      if (value === undefined) continue;
      if (!name || name.includes("=")) throw new TypeError("The name of an environment variable is not correct.");
      fields.push(field(Tag.environment, name + "=" + value));
    }
    if (this.#source.kind === "program") {
      for (const part of [this.#source.program, ...this.#source.arguments]) fields.push(field(Tag.argument, part));
      return Buffer.concat(fields);
    }
    const { raw, values } = this.#source;
    let kind: ShellKind | undefined = "posix";
    if (values.length > 0) {
      kind = shell === undefined ? await this.#host.shell() : shellKind(shell);
      if (!kind) throw new TypeError("alr does not know the quotes of the shell " + shell + ". Use .env() for the values.");
    }
    fields.push(field(Tag.command, compose(raw, values, kind)));
    return Buffer.concat(fields);
  }

  #run(): Promise<Output> {
    return (this.#running ??= traced(this.#site, async () => {
      const fields = [await this.#fields(), field(Tag.controller, hostname().slice(0, 100))];
      if (this.#limit !== undefined) fields.push(field(Tag.limit, String(this.#limit)));
      let became: { number: number; position: number } | undefined;
      const parts: [Buffer[], Buffer[]] = [[], []];
      const input = this.#input;
      const { code } = await logged(this.#host.name, "run", () => request({
        operation: RUN, target: this.#host.name, arguments: Buffer.concat(fields),
        ...(input === undefined ? {} : { input: chunksOf(input) }),
        onData: (channel, data) => {
          if (channel === RECORD) {
            const record = this.#host.readRecord(data);
            if (record.notPossible > 0) process.stderr.write(refusal(record.notPossible));
            else became = record;
            return;
          }
          const isError = channel === STDERR;
          parts[isError ? 1 : 0].push(Buffer.from(data));
          if (!this.#quiet) (isError ? process.stderr : process.stdout).write(data);
        },
      }), (result) => result.code).catch((error: unknown) => {
        if (!became || !(error instanceof AlrError) || error.status !== BECAME_JOB) throw error;
        throw new LongCommandError(error.message, this.#host.job(became.number), became.position,
          Buffer.concat(parts[0]), Buffer.concat(parts[1]));
      });
      const output = new Output(code, Buffer.concat(parts[0]), Buffer.concat(parts[1]));
      if (code !== 0 && this.#settings.throws) throw new ShellError(output, this.#quiet);
      return output;
    }));
  }

  /** Bun does not print the output if the Script reads it. */
  #read() {
    if (!this.#running) this.#quiet = true;
    return this.#run();
  }
  async text() {
    return (await this.#read()).text();
  }
  async json(): Promise<unknown> {
    return (await this.#read()).json();
  }
  async bytes() {
    return (await this.#read()).bytes();
  }
  async arrayBuffer() {
    return (await this.#read()).arrayBuffer();
  }
  async blob() {
    return (await this.#read()).blob();
  }
  lines() {
    const lines = this.#read().then((output) => splitLines(output.text()));
    return Object.assign(lines, {
      async *[Symbol.asyncIterator]() {
        yield* await lines;
      },
    });
  }

  /** Starts the command as a Job and does not wait for its end. */
  job() {
    if (this.#limit !== undefined) throw new TypeError("A Job has no limit.");
    if (this.#input !== undefined) throw new TypeError("Send the input with send() of the Job, not with .stdin().");
    return traced(this.#site, async () => this.#host.startJob(await this.#fields()));
  }

  then<A = Output, B = never>(
    done?: ((output: Output) => A | PromiseLike<A>) | null, failed?: ((reason: unknown) => B | PromiseLike<B>) | null,
  ): Promise<A | B> {
    return this.#run().then(done, failed);
  }
  catch<B = never>(failed?: ((reason: unknown) => B | PromiseLike<B>) | null) {
    return this.#run().catch(failed);
  }
  finally(done?: (() => void) | null) {
    return this.#run().finally(done);
  }
}
