import { afterEach, expect, test } from "bun:test";
import { appendFileSync, mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Client, hello, open, packet, result, Type } from "./broker_client";
import { program, Rig, run } from "./rig";

// A slow or incomplete connection must not take a place that another Controller needs.
const Operation = { search: 34, put: 50 };
const PASSWORD = "correct horse battery";
let rig: Rig;
let other: Record<string, string> | undefined;
afterEach(async () => {
  if (other) expect(await run("alr", ["stop"], other)).toMatchObject({ code: 0, err: "" });
  other = undefined;
  await rig.stop();
});

/** Another Controller on this PC. */
async function otherController({ trust }: { trust: boolean }) {
  other = { ALR_STATE_DIR: join(rig.root, "controller 2") };
  if (!trust) return other;
  const key = (await run("alr-broker", ["key"], other)).out;
  appendFileSync(join(rig.target, "trusted_controllers"), key);
  const target = (await run("alr-target", ["key", "--state", rig.target])).out;
  writeFileSync(join(other.ALR_STATE_DIR!, "trusted_targets"), target);
  return other;
}

/** Runs a program that reads passwords from stdin. */
async function type(name: string, args: string[], env: Record<string, string>, ...lines: string[]) {
  const child = Bun.spawn([program(name), ...args], {
    env: { ...process.env, ...env, ALR_TEST_PASSWORD_INPUT: "1" }, stdin: new Blob(lines.map((line) => `${line}\n`)),
    stdout: "ignore", stderr: "pipe", timeout: 60_000,
  });
  return { err: await new Response(child.stderr).text(), code: await child.exited };
}

test("connections that send a part of the first message do not stop a Controller or a login", async () => {
  rig = await Rig.start();
  await type("alr-target", ["password", "--state", rig.target], {}, PASSWORD, PASSWORD);
  // The start of a TLS record with 16 KB. Then one byte follows from time to time.
  const start = new Uint8Array([22, 3, 1, 0x40, 0, 1, 0, 0x3f, 0xfc, 3, 3]);
  const parts = [start, start.subarray(0, 3), start.subarray(0, 1)];
  const sockets = await Promise.all(Array.from({ length: 48 }, (_, i) => Bun.connect({
    hostname: "127.0.0.1", port: rig.port,
    socket: { open: (socket) => void socket.write(parts[i % parts.length]!), data() {}, error() {} },
  })));
  const timer = setInterval(() => sockets.forEach((socket) => socket.write(new Uint8Array([1]))), 100);
  try {
    expect((await rig.alr("ping", rig.address)).code).toBe(0);
    expect((await rig.alr("stop")).code).toBe(0);
    expect((await rig.alr("ping", rig.address)).code).toBe(0);
    const env = await otherController({ trust: false });
    expect(await type("alr", ["connect", rig.address], env, PASSWORD)).toEqual({ code: 0, err: "" });
  } finally {
    clearInterval(timer);
    sockets.forEach((socket) => socket.end());
  }
});

test("a Controller that does not read or send its data does not stop the work of another one", async () => {
  rig = await Rig.start();
  const env = await otherController({ trust: true });
  const folder = join(rig.root, "files");
  mkdirSync(folder);
  // The found lines are longer than all buffers of one request.
  writeFileSync(join(folder, "large.txt"), `${"n".repeat(200)}\n`.repeat(10_000));
  writeFileSync(join(folder, "small.txt"), "text");
  await rig.alr("ping", rig.address);
  const client = await Client.connect(rig.endpoint);
  client.send(hello());
  const text = (value: string) => new TextEncoder().encode(value);
  let stream = 0;
  // The client gives no credit for the searches, and sends nothing for the copies.
  for (let i = 0; i < 12; i++) {
    client.send(open(++stream, Operation.search, rig.address, new Uint8Array([0, 0, 1, ...text("n"), 0, 0, ...text(folder)])));
  }
  for (let i = 0; i < 12; i++) {
    client.send(open(++stream, Operation.put, rig.address, text(join(rig.root, `copy${i}`))));
  }
  // Requests that arrive together can start in any order. So each of the 12 copies can be one of the 4 that run.
  const waiting = new Set(Array.from({ length: 12 }, (_, i) => 13 + i));
  while (waiting.size > 4) {
    const refused = (await client.next((packet) => packet.type === Type.result))!;
    expect(result(refused)).toEqual({
      status: 4, code: 0, text: "4 copies of this Controller run on the Target. Wait until one ends.",
    });
    expect(waiting.delete(refused.stream)).toBe(true);
  }

  const found = await run("alr", ["find", rig.address, folder, "s*.txt"], env);
  expect(found).toEqual({ code: 0, out: "small.txt\n", err: "" });
  const pushed = await run("alr", ["push", rig.address, join(folder, "small.txt"), join(rig.root, "new.txt")], env);
  expect(pushed).toMatchObject({ code: 0, err: "" });

  // The 4 slow copies still wait for their data.
  for (const stream of waiting) client.send(packet(Type.cancel, undefined, { stream }));
  for (const stream of waiting) {
    expect(result((await client.next((one) => one.type === Type.result && one.stream === stream))!).status).toBe(5);
  }
  client.close();
}, 90_000);
