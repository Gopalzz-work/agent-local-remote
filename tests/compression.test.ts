import { afterEach, beforeEach, expect, test } from "bun:test";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Gate, Rig } from "./rig";

// The gate counts the encrypted bytes between the Broker and the Target Tool.
const size = 4_000_000;
const text = Buffer.alloc(size, "a line of a source file\n");
const noise = Buffer.from(crypto.getRandomValues(new Uint8Array(65536)));
const random = Buffer.concat(Array.from({ length: 61 }, (_, i) => Buffer.from(noise.map((byte) => byte ^ i))));

let rig: Rig;
let gate: Gate;
beforeEach(async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
});
afterEach(async () => {
  await rig.stop();
  gate.close();
});

async function alr(...args: string[]) {
  const result = await rig.alr(...args);
  expect(result).toMatchObject({ code: 0, err: "" });
  return result.out;
}

/** Copies the content to the Target and back. Returns the bytes on the network for each direction. */
async function copy(content: Buffer) {
  const [from, there, back] = ["from", "there", "back"].map((name) => join(rig.root, name));
  writeFileSync(from, content);
  const start = gate.bytes;
  await alr("push", gate.address, from, there);
  const pushed = gate.bytes;
  await alr("pull", gate.address, there, back);
  expect(readFileSync(back).equals(content)).toBe(true);
  return [pushed - start, gate.bytes - pushed];
}

test("text needs much less network traffic in both directions", async () => {
  for (const bytes of await copy(text)) expect(bytes).toBeLessThan(size / 10);
});

test("data that does not compress arrives without a change and does not become larger", async () => {
  for (const bytes of await copy(random)) {
    expect(bytes).toBeGreaterThan(random.length);
    expect(bytes).toBeLessThan(random.length * 1.05);
  }
});

test("compression can be turned off and on for a Target", async () => {
  expect(await alr("compression", gate.address)).toBe("Compression is on for new connections.\n");
  expect(await alr("compression", gate.address, "off")).toBe(
    "Compression is off for new connections. Use alr stop to end the connection that is in use now.\n");
  await alr("stop");
  for (const bytes of await copy(text)) expect(bytes).toBeGreaterThan(size);

  await rig.stopTarget();
  await rig.startTarget();
  await alr("stop");
  expect(JSON.parse(await alr("--json", "compression", gate.address)).data).toEqual({ compression: "off" });
  for (const bytes of await copy(text)) expect(bytes).toBeGreaterThan(size);

  await alr("compression", gate.address, "on");
  await alr("stop");
  for (const bytes of await copy(text)) expect(bytes).toBeLessThan(size / 10);
});

test("a wrong setting gets the usage text", async () => {
  const result = await rig.alr("compression", gate.address, "maybe");
  expect(result.code).toBe(255);
  expect(result.err).toStartWith("usage: alr compression <target> [on|off]");
});
