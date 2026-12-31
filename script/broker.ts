// The connection to the Broker. The packets are in src/link/packet.h, and the rules for the credit in
// src/link/link.h. One Script has one connection, with many streams.
import { readFileSync } from "node:fs";
import { AlrError } from "./errors";
import { alrProgram, endpointFile, isNewer, release, stateFolder } from "./state";

const Type = { hello: 1, open: 2, data: 3, end: 4, window: 5, result: 6, cancel: 7, ping: 8, pong: 9 } as const;
const HEADER = 16;
const BLOCK = 16384;
const WINDOW = 131072;
const RETURN_CREDIT = WINDOW / 4;
const OUTPUT_LIMIT = 1048576;
/** The Broker permits 32 streams for each connection. The Target runs 16 commands for each Controller. */
const MAX_REQUESTS = 16;
const CONNECT_MS = 10_000;
/** An operation of the Broker. It stops if no other program uses it. */
const REPLACE_BROKER = 0x8002;

export const Status = { ok: 0, badRequest: 2, canceled: 5 } as const;

export type Result = { code: number; text: string };
export type Chunk = { channel: number; data: Uint8Array };
export type Request = {
  operation: number;
  target: string;
  arguments?: Uint8Array;
  /** Sent to the Target, and then the end of the input. */
  input?: Iterable<Chunk> | AsyncIterable<Chunk>;
  onData?: (channel: number, data: Uint8Array) => void | Promise<void>;
  /** The request can wait for a long time, so it does not use one of the MAX_REQUESTS places. */
  waits?: boolean;
  signal?: AbortSignal;
};
type Answer = Result & { status: number };

function packet(type: number, stream: number, content: Uint8Array = new Uint8Array(), channel = 0) {
  const bytes = Buffer.alloc(HEADER + content.length);
  bytes.set([1, type, 0, channel]);
  bytes.writeUInt32BE(stream, 4);
  bytes.writeUInt32BE(content.length, 8);
  bytes.writeUInt32BE(content.length, 12);
  bytes.set(content, HEADER);
  return bytes;
}

export function number32(value: number) {
  const bytes = Buffer.alloc(4);
  bytes.writeUInt32BE(value);
  return bytes;
}

/** Wakes everything that waits for a change. */
class Signal {
  #waiting: (() => void)[] = [];
  wait() {
    return new Promise<void>((done) => this.#waiting.push(done));
  }
  wake() {
    for (const done of this.#waiting.splice(0)) done();
  }
}

class Stream {
  credit = WINDOW;
  returned = 0;
  result?: Answer;
  lost?: Error;
  received: Chunk[] = [];
  readonly changed = new Signal();
  constructor(readonly id: number) {}
  get over() {
    return this.result !== undefined || this.lost !== undefined;
  }
}

/**
 * Checks with alr that the pipe belongs to the Broker of this person. Another account can make a pipe with the name of a
 * Broker that ended. src/cli/broker_check.h explains the steps. Linux needs no check, because the socket is in the private
 * state folder.
 */
class BrokerCheck {
  readonly #child = Bun.spawn([alrProgram, "broker-check"], {
    env: { ...process.env, ALR_STATE_DIR: stateFolder() }, stdin: "pipe", stdout: "pipe", stderr: "ignore",
  });
  readonly #reader = this.#child.stdout.getReader();
  #text = "";

  /** The next line, or undefined at the end. */
  async #line() {
    const decoder = new TextDecoder();
    for (;;) {
      const end = this.#text.indexOf("\n");
      if (end >= 0) {
        const line = this.#text.slice(0, end);
        this.#text = this.#text.slice(end + 1);
        return line;
      }
      const { value, done } = await this.#reader.read();
      if (done) return undefined;
      this.#text += decoder.decode(value, { stream: true });
    }
  }

  /** The name of the pipe. undefined: no Broker of this person listens. */
  endpoint() {
    return this.#line();
  }

  /** Call it after the connection, and before the first byte goes out. */
  async isSame() {
    this.#child.stdin.write("\n");
    await this.#child.stdin.flush();
    return (await this.#line()) === "same";
  }

  /** After this, the check has no connection to the Broker. */
  async end() {
    await this.#child.stdin.end();
    await this.#child.exited;
  }
}

class Connection {
  closed = false;
  /** The version of the Broker. */
  version = "";
  #socket?: Bun.Socket;
  #input: Buffer = Buffer.alloc(0);
  #output: Uint8Array[] = [];
  #outputBytes = 0;
  #streams = new Map<number, Stream>();
  #lastId = 0;
  #ready = false;
  readonly #changed = new Signal();

  /** undefined: no Broker listens. */
  static async open(): Promise<Connection | undefined> {
    const connection = new Connection();
    const check = process.platform === "win32" ? new BrokerCheck() : undefined;
    let socket: Bun.Socket;
    try {
      const endpoint = check ? await check.endpoint() : readFileSync(endpointFile(), "utf8");
      if (endpoint === undefined) return undefined;
      socket = await Bun.connect({
        unix: endpoint,
        socket: {
          data: (_, bytes) => connection.#receive(bytes),
          drain: () => connection.#flush(),
          close: () => connection.#lose("The connection to the Broker was lost."),
          error: () => connection.#lose("The connection to the Broker was lost."),
        },
      });
      if (check && !(await check.isSame())) {
        socket.end();
        return undefined;
      }
    } catch {
      return undefined;
    } finally {
      await check?.end();
    }
    connection.#socket = socket;
    connection.#send(packet(Type.hello, 0, Buffer.from("\x01\0\0\0" + release())));
    const timer = setTimeout(() => connection.#lose("The Broker does not answer."), CONNECT_MS);
    // A Broker that stops now can accept the connection, but it does not say HELLO.
    while (!connection.#ready && !connection.closed) await connection.#changed.wait();
    clearTimeout(timer);
    if (connection.closed) return undefined;
    // A Script that waits for nothing else can end.
    if (connection.#streams.size === 0) socket.unref();
    return connection;
  }

  /**
   * A Broker of an older version can still run after an update of alr. It ends if no other program uses it, and else
   * this Script uses it too. The CLI has the same rule: keep_broker in src/cli/client.c. False: it ends.
   */
  async keep() {
    if (!isNewer(release(), this.version)) return true;
    try {
      return (await this.run({ operation: REPLACE_BROKER, target: "" })).status !== Status.ok;
    } catch {
      return false; // It was lost.
    }
  }

  close() {
    this.#lose("The connection to the Broker was closed.");
  }

  async run(request: Request): Promise<Answer> {
    const target = Buffer.from(request.target);
    if (target.length > 127) throw new AlrError("The name of the Target is not correct.");
    const operation = Buffer.from([request.operation >> 8, request.operation & 0xff, target.length]);
    const content = Buffer.concat([operation, target, request.arguments ?? new Uint8Array()]);
    if (content.length > BLOCK) throw new AlrError("The command or the path is too long.");
    const stream = new Stream(++this.#lastId);
    this.#streams.set(stream.id, stream);
    this.#socket?.ref();
    const cancel = () => {
      if (!stream.over) this.#send(packet(Type.cancel, stream.id));
    };
    request.signal?.addEventListener("abort", cancel);
    try {
      stream.credit -= content.length + HEADER;
      this.#send(packet(Type.open, stream.id, content));
      if (request.signal?.aborted) cancel();
      const [sent, received] = await Promise.allSettled([
        this.#sendInput(stream, request.input ?? []), this.#read(stream, request.onData),
      ]);
      if (sent.status === "rejected") throw sent.reason;
      if (received.status === "rejected") throw received.reason;
      return received.value;
    } finally {
      request.signal?.removeEventListener("abort", cancel);
      this.#streams.delete(stream.id);
      if (this.#streams.size === 0) this.#socket?.unref();
    }
  }

  async #sendInput(stream: Stream, input: NonNullable<Request["input"]>) {
    try {
      for await (const { channel, data } of input) {
        for (let at = 0; at < data.length; at += BLOCK) {
          const part = data.subarray(at, at + BLOCK);
          while (!stream.over && stream.credit < part.length + HEADER) await stream.changed.wait();
          while (!stream.over && this.#outputBytes > OUTPUT_LIMIT) await this.#changed.wait();
          if (stream.over) return;
          stream.credit -= part.length + HEADER;
          this.#send(packet(Type.data, stream.id, part, channel));
        }
      }
      if (!stream.over) this.#send(packet(Type.end, stream.id));
    } catch (error) {
      // Without END the Target changes nothing.
      if (!stream.over) this.#send(packet(Type.cancel, stream.id));
      throw error;
    }
  }

  async #read(stream: Stream, onData: Request["onData"]): Promise<Answer> {
    let failed: { error: unknown } | undefined;
    for (;;) {
      const chunk = stream.received.shift();
      if (!chunk) {
        if (stream.result) {
          if (failed) throw failed.error;
          return stream.result;
        }
        if (stream.lost) throw stream.lost;
        await stream.changed.wait();
        continue;
      }
      try {
        if (!failed) await onData?.(chunk.channel, chunk.data);
      } catch (error) {
        failed = { error };
        if (!stream.over) this.#send(packet(Type.cancel, stream.id));
      }
      stream.returned += chunk.data.length + HEADER;
      if (stream.returned >= RETURN_CREDIT && !stream.over) {
        this.#send(packet(Type.window, stream.id, number32(stream.returned)));
        stream.returned = 0;
      }
    }
  }

  #send(bytes: Uint8Array) {
    this.#output.push(bytes);
    this.#outputBytes += bytes.length;
    this.#flush();
  }

  #flush() {
    let first = this.#output[0];
    while (first && this.#socket && !this.closed) {
      const sent = Math.max(0, this.#socket.write(first));
      this.#outputBytes -= sent;
      if (sent < first.length) {
        this.#output[0] = first.subarray(sent);
        break;
      }
      this.#output.shift();
      first = this.#output[0];
    }
    this.#changed.wake();
  }

  #lose(text: string) {
    if (this.closed) return;
    this.closed = true;
    for (const stream of this.#streams.values()) {
      if (!stream.result) stream.lost = new AlrError(text);
      stream.changed.wake();
    }
    this.#changed.wake();
    this.#socket?.end();
  }

  #receive(bytes: Uint8Array) {
    this.#input = this.#input.length === 0 ? Buffer.from(bytes) : Buffer.concat([this.#input, bytes]);
    let at = 0;
    while (this.#input.length - at >= HEADER) {
      const size = this.#input.readUInt32BE(at + 8);
      if (this.#input[at] !== 1 || this.#input[at + 2] !== 0 || size > BLOCK) {
        return this.#lose("The Broker has another version than the Script library. Run \"alr stop\".");
      }
      if (this.#input.length - at < HEADER + size) break;
      const content = this.#input.subarray(at + HEADER, at + HEADER + size);
      this.#handle(this.#input[at + 1] ?? 0, this.#input[at + 3] ?? 0, this.#input.readUInt32BE(at + 4), content);
      at += HEADER + size;
    }
    this.#input = this.#input.subarray(at);
  }

  #handle(type: number, channel: number, id: number, content: Buffer) {
    if (type === Type.hello) {
      this.#ready = true;
      this.version = content.subarray(4).toString("utf8");
      return this.#changed.wake();
    }
    if (type === Type.ping) return this.#send(packet(Type.pong, 0));
    const stream = this.#streams.get(id);
    if (!stream) return;
    if (type === Type.data) stream.received.push({ channel, data: content });
    if (type === Type.window) stream.credit += content.readUInt32BE(0);
    if (type === Type.result) {
      stream.result = {
        status: content.readUInt32BE(0), code: content.readUInt32BE(4), text: content.subarray(8).toString("utf8"),
      };
    }
    stream.changed.wake();
  }
}

const member = (value: unknown, name: string): unknown =>
  typeof value === "object" && value !== null ? Reflect.get(value, name) : undefined;

/** Runs a command of alr in its own process. It writes its own lines in the log. */
export async function runAlr(args: string[]) {
  const child = Bun.spawn([alrProgram, "--json", ...args], {
    env: { ...process.env, ALR_STATE_DIR: stateFolder() }, stdin: "ignore", stdout: "pipe", stderr: "pipe",
  });
  const [out, err] = await Promise.all([new Response(child.stdout).text(), new Response(child.stderr).text()]);
  await child.exited;
  let answer: unknown;
  try {
    answer = JSON.parse(out);
  } catch {
    throw new AlrError(err.trim() || "The program alr did not answer.");
  }
  const textOf = (name: string) => {
    const value = member(answer, name);
    return typeof value === "string" ? value : "";
  };
  const numberOf = (name: string) => {
    const value = member(member(answer, "data"), name);
    return typeof value === "number" ? value : 0;
  };
  return { error: textOf("error"), stderr: textOf("stderr"), numberOf };
}

/** The full plain output of a command of alr. */
export async function readAlr(args: string[]) {
  const child = Bun.spawn([alrProgram, "--full", ...args], {
    env: { ...process.env, ALR_STATE_DIR: stateFolder() }, stdin: "ignore", stdout: "pipe", stderr: "pipe",
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  if (code !== 0) throw new AlrError(err.trim().replace(/^error: /, "") || "The program alr failed.");
  return out;
}

async function connect(target: string): Promise<Connection> {
  const open = await Connection.open();
  if (open && (await open.keep())) return open;
  open?.close();
  // Only alr can start a Broker. "alr script" did it, but a Broker stops after some time without a request.
  const { error } = await runAlr(["ping", target]);
  const again = await Connection.open();
  if (!again) throw new AlrError(error || "The Broker does not run.");
  return again;
}

let current: Promise<Connection> | undefined;

async function connection(target: string): Promise<Connection> {
  for (;;) {
    const waiting = (current ??= connect(target));
    try {
      const open = await waiting;
      if (!open.closed) return open;
    } catch (error) {
      if (current === waiting) current = undefined;
      throw error;
    }
    if (current === waiting) current = undefined;
  }
}

let running = 0;
const place = new Signal();

/** Runs one operation on a Target. Every status except OK is an error. */
export async function request(options: Request): Promise<Result> {
  const counts = !options.waits;
  while (counts && running >= MAX_REQUESTS) await place.wait();
  if (counts) running++;
  try {
    const result = await (await connection(options.target)).run(options);
    if (result.status !== Status.ok) throw new AlrError(result.text || "The request failed.", result.status);
    return result;
  } finally {
    if (counts) running--;
    place.wake();
  }
}
