import { afterEach, expect, test } from "bun:test";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { Gate, Rig, run } from "./rig";

let rig: Rig;
let gate: Gate | undefined;
afterEach(async () => {
  await rig.stop();
  gate?.close();
  gate = undefined;
});

async function until(ready: () => boolean, limit = 10_000) {
  const end = Date.now() + limit;
  while (!ready()) {
    if (Date.now() > end) throw new Error("It did not occur in time.");
    await Bun.sleep(50);
  }
}

test("ping starts the Broker and prints the answer of the Target", async () => {
  rig = await Rig.start();
  expect(rig.brokerRuns).toBe(false);
  const result = await rig.alr("ping", rig.address);
  expect(result.err).toBe("");
  expect(result.out).toMatch(new RegExp(`^${rig.address} answered in \\d+ ms\\n$`));
  expect(result.code).toBe(0);
  expect(rig.brokerRuns).toBe(true);
});

test("later commands use the same Broker and the same connection", async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
  await rig.alr("ping", gate.address);
  const endpoint = rig.endpoint;
  for (let i = 0; i < 3; i++) expect((await rig.alr("ping", gate.address)).code).toBe(0);
  expect(rig.endpoint).toBe(endpoint);
  expect(gate.connections).toBe(1);
});

test("commands that start together start one Broker and one connection", async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
  const results = await Promise.all(Array.from({ length: 8 }, () => rig.alr("ping", gate!.address)));
  expect(results.map((result) => result.err).join("")).toBe("");
  expect(gate.connections).toBe(1);
});

test("16 requests wait on one connection at the same time", async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
  await rig.alr("ping", gate.address);
  gate.block();
  let finished = 0;
  const requests = Array.from({ length: 16 }, () =>
    rig.alr("ping", gate!.address, "--bytes", "100000").finally(() => finished++));
  await Bun.sleep(3000);
  expect(finished).toBe(0);
  gate.unblock();
  expect((await Promise.all(requests)).map((result) => result.code)).toEqual(Array(16).fill(0));
  expect(gate.connections).toBe(1);
});

test("100 MB comes back with no change", async () => {
  rig = await Rig.start();
  const result = await rig.alr("ping", rig.address, "--bytes", "100000000");
  expect(result.err).toBe("");
  expect(result.out).toContain("sent 100000000 bytes back");
});

test("small requests are fast during a large transfer, and the Broker continues when it is stopped", async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  const large = rig.start("ping", rig.address, "--bytes", "4000000000");
  await Bun.sleep(300);
  for (let i = 0; i < 5; i++) {
    const small = await rig.alr("ping", rig.address);
    expect(small.code).toBe(0);
    expect(Number(/in (\d+) ms/.exec(small.out)?.[1])).toBeLessThan(500);
  }
  expect(large.exitCode).toBeNull();
  large.kill();
  await large.exited;
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});

test("the Target Tool continues after bytes that are not TLS", async () => {
  rig = await Rig.start();
  const closed = Promise.withResolvers<void>();
  await Bun.connect({
    hostname: "127.0.0.1", port: rig.port,
    socket: { open: (socket) => void socket.write("GET / HTTP/1.1\r\n\r\n"), data() {}, close: () => closed.resolve() },
  });
  await closed.promise;
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});

test("the Target refuses a Controller key that is not in its list", async () => {
  rig = await Rig.start({ trust: false });
  await Bun.write(join(rig.controller, "trusted_targets"), (await run("alr-target", ["key", "--state", rig.target])).out);
  const result = await rig.alr("ping", rig.address);
  expect(result.err).toBe(`error: ${rig.address}: The Target does not know the key of this Controller. Use alr connect.\n`);
  expect(result.code).toBe(255);
});

test("the Controller refuses a Target key that is not in its list", async () => {
  rig = await Rig.start({ trust: false });
  await Bun.write(join(rig.target, "trusted_controllers"), (await run("alr-broker", ["key"], rig.env)).out);
  const result = await rig.alr("ping", rig.address);
  expect(result.err).toBe(`error: ${rig.address}: The Controller does not know the key of this Target. Use alr connect.\n`);
  expect(result.code).toBe(255);
});

test("a key stays the same", async () => {
  rig = await Rig.start();
  const key = await run("alr-broker", ["key"], rig.env);
  expect(readFileSync(join(rig.target, "trusted_controllers"), "utf8")).toBe(key.out);
});

test("an address where no Target listens gives a clear error", async () => {
  rig = await Rig.start();
  await rig.stopTarget();
  const result = await rig.alr("ping", rig.address);
  expect(result.err).toBe(`error: ${rig.address}: No program listens on this port.\n`);
  expect(result.code).toBe(255);
});

test("a Target that accepts but does not answer gives a clear error", async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
  gate.block();
  const result = await rig.alr("ping", gate.address);
  expect(result.err).toBe(`error: ${gate.address}: No answer came in time.\n`);
  expect(result.code).toBe(255);
});

test("a Target that stops to answer gives a clear error, and the next command connects again", async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
  await rig.alr("ping", gate.address);
  gate.block();
  const result = await rig.alr("ping", gate.address);
  expect(result.err).toBe(`error: ${gate.address}: The other side does not answer.\n`);
  gate.unblock();
  expect((await rig.alr("ping", gate.address)).code).toBe(0);
  expect(gate.connections).toBe(2);
});

test("ping works again after the Target Tool starts again", async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  await rig.stopTarget();
  await rig.startTarget();
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});

test("a wrong address gives a clear error", async () => {
  rig = await Rig.start();
  for (const address of ["not-an-ip", "127.0.0.1:0", "127.0.0.1:70000", "[::1", "1.2.3.4.5"]) {
    const result = await rig.alr("ping", address);
    expect(result.err).toBe("error: The Target is not a correct IP address.\n");
    expect(result.code).toBe(255);
  }
});

test("wrong arguments print the usage", async () => {
  rig = await Rig.start();
  const result = await rig.alr("ping");
  expect(result).toEqual({ code: 255, out: "", err: "usage: alr ping <target> [--bytes <number>]\n" });
});

test("stop ends the Broker immediately, also during a request", async () => {
  rig = await Rig.start();
  gate = new Gate(rig.port);
  await rig.alr("ping", gate.address);
  gate.block();
  const request = rig.alr("ping", gate.address);
  await Bun.sleep(1000);
  const start = Date.now();
  expect(await rig.alr("stop")).toEqual({ code: 0, out: "The Broker stopped.\n", err: "" });
  expect(Date.now() - start).toBeLessThan(3000);
  expect(rig.brokerRuns).toBe(false);
  expect(await request).toEqual({ code: 255, out: "", err: "error: The connection to the Broker was lost.\n" });
  expect(await rig.alr("stop")).toEqual({ code: 0, out: "The Broker did not run.\n", err: "" });
  gate.unblock();
  expect((await rig.alr("ping", gate.address)).code).toBe(0);
});

test("the Broker stops after the idle time, but not before", async () => {
  rig = await Rig.start({ env: { ALR_BROKER_IDLE_SECONDS: "3" } });
  await rig.alr("ping", rig.address);
  await Bun.sleep(2000);
  await rig.alr("ping", rig.address);
  await Bun.sleep(2000);
  expect(rig.brokerRuns).toBe(true);
  await until(() => !rig.brokerRuns, 5000);
});
