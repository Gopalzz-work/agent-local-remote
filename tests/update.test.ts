import { afterEach, beforeEach, expect, test } from "bun:test";
import { createHash } from "node:crypto";
import { appendFileSync, copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { Client, hello, open, packet, result, Type } from "./broker_client";
import { Gate, program, Rig, run } from "./rig";
import { controller as makeController, exe, type Kind, NEXT, OLD, script, STRICT, system, versionFile } from "./versions";

// A copy of the Target Tool runs, so that an update does not change the build folder.
const UPDATE = 70;

let rig: Rig;
let gates: Gate[] = [];
let others: (() => Promise<unknown>)[] = [];

beforeEach(async () => {
  rig = await Rig.start();
  await rig.stopTarget();
  mkdirSync(join(rig.root, "installed"));
  rig.targetProgram = join(rig.root, "installed", exe("alr-target"));
  copyFileSync(program("alr-target"), rig.targetProgram);
  await rig.startTarget();
}, 60_000);

afterEach(async () => {
  gates.splice(0).forEach((gate) => gate.close());
  for (const stop of others.splice(0)) await stop();
  await rig.stop();
}, 60_000);

const controller = (kind: "next" | "strict", target: Kind = kind) => makeController(rig.root, kind, target);

/** Another PC with its own key and state folder. */
async function secondController(cli: string) {
  const env = { ALR_STATE_DIR: join(rig.root, "second") };
  const key = await run("alr-broker", ["key"], env);
  copyFileSync(join(rig.controller, "trusted_targets"), join(env.ALR_STATE_DIR, "trusted_targets"));
  appendFileSync(join(rig.target, "trusted_controllers"), key.out);
  others.push(() => run(cli, ["stop"], env));
  return (...args: string[]) => run(cli, args, env);
}

const installed = async () => (await run(rig.targetProgram, ["--version"])).out.trim().split(" ")[1];
const files = () => readdirSync(dirname(rig.targetProgram)).filter((name) => !name.includes(".old-")).sort();

async function until(condition: () => boolean | Promise<boolean>) {
  for (let i = 0; i < 600; i++) {
    if (await condition()) return;
    await Bun.sleep(50);
  }
  throw new Error("It did not occur in time.");
}

/** A command that ends when the file exists. */
const waiter = (path: string) => ["--exec", process.execPath, "-e",
  `while (!require("fs").existsSync(${JSON.stringify(path)})) await Bun.sleep(20); console.log("released")`];

/** The Broker writes a problem in its log, and rig.stop accepts no text there. */
async function brokerLog(cli = rig.cli) {
  expect((await run(cli, ["stop"], rig.env)).code).toBe(0);
  const path = join(rig.controller, "broker-error.log");
  const text = readFileSync(path, "utf8");
  rmSync(path);
  return text;
}

/** Sends the operation UPDATE with no check of the Controller. */
async function sendUpdate(version: string, content: Uint8Array, hash = createHash("sha256").update(content).digest()) {
  await rig.alr("ping", rig.address); // It starts the Broker.
  const client = await Client.connect(rig.endpoint);
  const head = new Uint8Array(80);
  const text = new TextEncoder().encode("a script");
  [[content, hash] as const, [text, createHash("sha256").update(text).digest()] as const].forEach(([file, sum], i) => {
    new DataView(head.buffer).setBigUint64(i * 40, BigInt(file.length));
    head.set(sum, i * 40 + 8);
  });
  client.send(hello(), open(1, UPDATE, rig.address, new TextEncoder().encode(version)));
  client.send(packet(Type.data, head, { stream: 1 }));
  client.send(packet(Type.data, new Uint8Array([...content, ...text]), { stream: 1 }), packet(Type.end, undefined, { stream: 1 }));
  const answer = await client.next((one) => one.type === Type.result && one.stream === 1);
  client.close();
  return result(answer!);
}

test("after an update, no process of the Target Tool can be stopped with alr kill", async () => {
  rig.cli = controller("next");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(await installed()).toBe(NEXT);
  const [head, ...lines] = (await rig.alr("--full", "ps", rig.address)).out.trimEnd().split("\n").map((line) => line.split("\t"));
  const field = (line: string[], name: string) => line[head!.indexOf(name)]!;
  // The new version is a child of the process that was started first. The helper of ps is not in this list.
  const children = lines.filter((line) => field(line, "parent") === String(rig.targetProcess)
    && field(line, "command").includes(" run ")).map((line) => field(line, "id"));
  expect(children.length).toBe(1);
  for (const id of [String(rig.targetProcess), ...children]) {
    const { code, err } = await rig.alr("kill", rig.address, id);
    expect({ id, code, err }).toEqual({ id, code: 255, err: expect.stringContaining("This process is the Target Tool") });
  }
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});

test("a newer Controller updates the Target Tool at the next connection, and its command works", async () => {
  const identity = readFileSync(join(rig.target, "identity.pem"), "utf8");
  expect(await rig.alr("ping", rig.address)).toMatchObject({ code: 0 });
  rig.cli = controller("next");
  expect(await rig.alr("run", rig.address, "echo works")).toMatchObject({ code: 0, err: "", out: expect.stringMatching(/^works\r?\n$/) });
  expect(await installed()).toBe(NEXT);
  expect(files()).toEqual([exe("alr-target")]);
  expect(readFileSync(join(rig.target, "identity.pem"), "utf8")).toBe(identity);
  // The new Target Tool ends together with the process that was started first.
  await rig.stopTarget();
  await until(async () => (await rig.alr("ping", rig.address)).code === 255);
  // A normal start uses the new file.
  await rig.startTarget();
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  // On Windows, the old program was in use until now.
  expect(readdirSync(dirname(rig.targetProgram))).toEqual([exe("alr-target")]);
}, 120_000);

test("commands that start at the same time all wait for the new version", async () => {
  rig.cli = controller("next");
  const results = await Promise.all(Array.from({ length: 6 }, (_, i) => rig.alr("run", rig.address, `echo ${i}`)));
  expect(results.map(({ code, out }) => [code, out.trim()])).toEqual(results.map((_, i) => [0, String(i)]));
  expect(await installed()).toBe(NEXT);
}, 120_000);

test("a Target Tool that was updated can be updated again, and it refuses a Controller that is too old", async () => {
  const old = rig.cli;
  rig.cli = controller("next");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  rig.cli = controller("strict");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(await installed()).toBe(STRICT);
  expect((await rig.alr("stop")).code).toBe(0);
  rig.cli = old;
  for (const args of [["ping", rig.address], ["connect", rig.address], ["run", rig.address, "echo never"]]) {
    expect(await rig.alr(...args)).toEqual({
      code: 255, out: "",
      err: `error: This Controller has alr version ${OLD}, which is too old. The Target Tool has version ${STRICT} and needs ` +
        `version ${NEXT} or later on the Controller. Install a newer alr on this PC.\n`,
    });
  }
}, 120_000);

test("an older Controller works with a newer Target Tool and never replaces it", async () => {
  await rig.stopTarget();
  // A helper process can use the old program for a short time after the stop. Then only a new name is possible.
  renameSync(rig.targetProgram, rig.targetProgram.replace("alr-target", "alr-target.old-test"));
  copyFileSync(versionFile("next", "alr-target"), rig.targetProgram);
  await rig.startTarget();
  expect(await rig.alr("run", rig.address, "echo works")).toMatchObject({ code: 0, out: expect.stringMatching(/^works/) });
  for (const version of [OLD, NEXT]) {
    expect(await sendUpdate(version, new Uint8Array(10))).toMatchObject({
      status: 1, text: `The Target Tool has version ${NEXT}. Only a newer version can replace it.`,
    });
  }
  expect(await installed()).toBe(NEXT);
}, 120_000);

test("a program with a wrong hash or another version is never used", async () => {
  const text = new TextEncoder().encode("not a program");
  expect(await sendUpdate(NEXT, text, Buffer.alloc(32, 1))).toMatchObject({ status: 1, text: "The hash of the new program is wrong." });
  expect((await sendUpdate(NEXT, text)).text).toStartWith("The new program does not start on this Target");
  expect((await sendUpdate("x", text)).status).toBe(1);
  expect(files()).toEqual([exe("alr-target")]);
  expect(await installed()).toBe(OLD);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
}, 120_000);

test("a Controller with an unknown key cannot update", async () => {
  writeFileSync(join(rig.target, "trusted_controllers"), "");
  rig.cli = controller("next");
  expect((await rig.alr("ping", rig.address)).err).toContain("The Target does not know the key of this Controller.");
  expect(await installed()).toBe(OLD);
  expect(files()).toEqual([exe("alr-target")]);
}, 120_000);

test("the update waits for a command of another Controller, and a Job continues", async () => {
  const [commandFile, jobFile] = [join(rig.root, "end command"), join(rig.root, "end job")];
  const second = await secondController(controller("next"));
  const command = rig.alr("run", rig.address, ...waiter(commandFile));
  const job = (await rig.alr("job", "start", rig.address, ...waiter(jobFile))).out.trim();
  await until(async () => (await rig.alr("job", "list", rig.address)).out.includes("runs"));
  // The newer Controller does not wait for the other one. The old version does its request.
  expect((await second("ping", rig.address)).code).toBe(0);
  await Bun.sleep(1000);
  expect(await installed()).toBe(OLD);
  writeFileSync(commandFile, "");
  expect(await command).toMatchObject({ code: 0, out: "released\n" });
  // Windows gives the old file another name first, so the program can be missing for a moment.
  await until(async () => existsSync(rig.targetProgram) && (await installed().catch(() => "")) === NEXT);
  await until(async () => (await second("job", "list", rig.address)).out.includes("runs"));
  writeFileSync(jobFile, "");
  expect(await second("job", "wait", rig.address, job)).toMatchObject({ code: 0 });
  expect((await second("job", "read", rig.address, job)).out).toContain("released");
  expect((await second("stop")).code).toBe(0);
}, 120_000);

const RESTARTS = "The Target Tool starts a new version now.";

test("clients that wait for a Job do not block the update, and they get a clear error", async () => {
  const file = join(rig.root, "end job");
  const second = await secondController(controller("next"));
  const job = (await rig.alr("job", "start", rig.address, ...waiter(file))).out.trim();
  const clients = [["job", "wait", rig.address, job], ["job", "read", rig.address, job, "--follow"]].map((args) => rig.alr(...args));
  await Bun.sleep(1000);
  expect((await second("ping", rig.address)).code).toBe(0);
  expect(await installed()).toBe(NEXT);
  for (const client of clients) {
    expect(await client).toEqual({ code: 255, out: "", err: `error: ${RESTARTS} The operation stopped before its end and changed nothing. Try it again.\n` });
  }
  writeFileSync(file, "");
  expect(await second("job", "wait", rig.address, job)).toMatchObject({ code: 0 });
  expect((await second("job", "read", rig.address, job)).out).toContain("released");
  expect((await second("stop")).code).toBe(0);
}, 120_000);

test("commands that always overlap do not block the update, and none of them is lost", async () => {
  const second = await secondController(controller("next"));
  const commands: ReturnType<Rig["alr"]>[] = [];
  let updated = false;
  const feed = (async () => {
    for (let i = 0; i < 60 && !updated; i++) {
      commands.push(rig.alr("run", rig.address, "--exec", process.execPath, "-e", "await Bun.sleep(2000); console.log('done')"));
      await Bun.sleep(500);
    }
  })();
  await Bun.sleep(1500);
  const ping = await second("ping", rig.address);
  const version = await installed();
  updated = true;
  await feed;
  expect(ping.code).toBe(0);
  expect(version).toBe(NEXT);
  const results = await Promise.all(commands);
  for (const { code, out, err } of results) {
    // The command ran completely, or it did not start.
    if (code === 0) expect(out).toBe("done\n");
    else expect({ code, out, err }).toEqual({ code: 255, out: "", err: `error: ${RESTARTS} The operation did not start. Try it again.\n` });
  }
  expect(results.some(({ code }) => code === 0)).toBeTrue();
  expect((await second("stop")).code).toBe(0);
}, 120_000);

test("a long command holds the update and new commands back only for a limited time", async () => {
  const file = join(rig.root, "end");
  await rig.stopTarget();
  rig.targetEnv = { ALR_UPDATE_WAIT_SECONDS: "30" };
  await rig.startTarget();
  const second = await secondController(controller("next"));
  const long = rig.alr("run", rig.address, ...waiter(file));
  await until(async () => (await rig.alr("--full", "ps", rig.address)).out.includes("existsSync"));
  const first = second("run", rig.address, "echo new");
  // The update needs some time before it is ready. Then it holds one of these commands for most of its 10 s.
  let longest = 0;
  const end = Date.now() + 25_000;
  while (longest < 5000 && Date.now() < end) {
    const start = Date.now();
    expect(await rig.alr("run", rig.address, "echo old")).toMatchObject({ code: 0, out: expect.stringMatching(/^old/), err: "" });
    longest = Math.max(longest, Date.now() - start);
  }
  expect(longest).toBeGreaterThan(5000);
  expect(longest).toBeLessThan(20_000);
  expect(await first).toMatchObject({ code: 0, out: expect.stringMatching(/^new/), err: "" });
  // After the end of the wait, the old version continues with no hold.
  const log = join(rig.root, "second", "broker-error.log");
  await until(() => existsSync(log) && readFileSync(log, "utf8").endsWith("\n"));
  expect(files()).toEqual([exe("alr-target")]);
  writeFileSync(file, "");
  expect(await long).toMatchObject({ code: 0, out: "released\n" });
  expect(await installed()).toBe(OLD);
  expect((await second("stop")).code).toBe(0);
  expect(readFileSync(log, "utf8")).toBe("update: Other commands did not end in time, so the old version continues. The next connection tries the update again.\n");
}, 120_000);

for (const mode of ["ends", "hang"]) {
  test(`the old version comes back if the new one does not start: it ${mode}`, async () => {
    await rig.stopTarget();
    rig.targetEnv = { ALR_TEST_BROKEN: mode };
    await rig.startTarget();
    const copy = join(dirname(rig.targetProgram), script);
    writeFileSync(copy, "old");
    rig.cli = controller("next", "broken");
    expect(await rig.alr("run", rig.address, "echo works")).toMatchObject({ code: 0, out: expect.stringMatching(/^works/) });
    expect(await installed()).toBe(OLD);
    expect(files()).toEqual([exe("alr-target"), script]);
    expect(readFileSync(copy, "utf8")).toBe("old");
    const reason = "update: This version did not start on the Target before, so the old version came back.\n";
    expect(await brokerLog()).toBe(reason);
    // The next connection does not stop the Target Tool again for the same program.
    const gate = new Gate(rig.port);
    gates.push(gate);
    expect((await rig.alr("ping", gate.address)).code).toBe(0);
    expect(gate.connections).toBe(1);
    expect(await brokerLog()).toBe(reason);
    // A program without the defect works.
    rig.cli = controller("next");
    expect((await rig.alr("ping", rig.address)).code).toBe(0);
    expect(await installed()).toBe(NEXT);
    // The removal needs the script of the version that is installed.
    expect(readFileSync(copy, "utf8")).toEndWith("# next\n");
  }, 180_000);
}

test("without a program for the system of the Target, the old version continues", async () => {
  rig.cli = controller("next");
  rmSync(join(dirname(rig.cli), "kit"), { recursive: true });
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(await installed()).toBe(OLD);
  expect(await brokerLog()).toBe(`update: The folder kit beside alr has no program or no setup script for the system ${system}.\n`);
}, 120_000);

test("a newer alr replaces the Broker of an older one, but not while another program uses it", async () => {
  const file = join(rig.root, "end");
  const command = rig.alr("run", rig.address, ...waiter(file));
  await until(() => rig.brokerRuns);
  const first = rig.endpoint;
  const old = rig.cli;
  await until(async () => (await rig.alr("ping", rig.address)).code === 0);
  rig.cli = controller("next");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(rig.endpoint).toBe(first);
  writeFileSync(file, "");
  expect(await command).toMatchObject({ code: 0, out: "released\n" });
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(await installed()).toBe(NEXT); // Only the new Broker can do this.
  // An older alr uses the newer Broker.
  const second = rig.endpoint;
  rig.cli = old;
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(rig.endpoint).toBe(second);
  expect(existsSync(join(rig.controller, "broker-error.log"))).toBeTrue();
}, 120_000);
