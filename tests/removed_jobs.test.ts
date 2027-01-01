// The Jobs of a Controller that loses its access: "alr controllers --remove" and "alr remove".
import { afterEach, beforeEach, expect, test } from "bun:test";
import { existsSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { hostname } from "node:os";
import { join } from "node:path";
import { Client, hello, open, result, Type } from "./broker_client";
import { Rig, run } from "./rig";

const windows = process.platform === "win32";
const helper = [process.execPath, join(import.meta.dir, "fixtures", "program.ts")];
/** A small program that waits for its input. */
const waits = windows ? ["findstr", "x"] : ["cat"];

let rig: Rig;
let own: string;
let target: string;
let other: { env: Record<string, string>; id: string; alr: (...args: string[]) => ReturnType<typeof run> };
beforeEach(async () => {
  rig = await Rig.start();
  const env = { ALR_STATE_DIR: join(rig.root, "other") };
  const key = (await run("alr-broker", ["key"], env)).out;
  other = { env, id: key.trim(), alr: (...args) => run("alr", args, env) };
  own = (await run("alr-broker", ["key"], rig.env)).out.trim();
  target = readFileSync(join(rig.controller, "trusted_targets"), "utf8");
  trust(other);
});
/** No Job and no holder can stay after a test. */
afterEach(async () => {
  await other.alr("stop");
  trust({ env: rig.env, id: own });
  for (const line of await jobs()) {
    if (line.includes("  runs  ")) await rig.alr("job", "stop", rig.address, line.split(" ")[0]!);
  }
  await until(() => holders().length === 0);
  await rig.stop();
});

/** Gives access to a Controller that lost it. */
function trust({ env, id }: { env: Record<string, string>; id: string }) {
  writeFileSync(join(env.ALR_STATE_DIR!, "trusted_targets"), target);
  const file = join(rig.target, "trusted_controllers");
  const list = readFileSync(file, "utf8");
  if (!list.includes(id)) writeFileSync(file, `${list}${id}\n`);
}

/** Starts a Job of the second Controller, or of the first one. */
async function start(args: string[], env = other.env) {
  const started = await run("alr", ["job", "start", rig.address, "--exec", ...args], env);
  expect(started).toMatchObject({ code: 0, err: "" });
  return started.out.trim();
}
async function jobs() {
  const { code, out } = await rig.alr("--full", "job", "list", rig.address);
  expect(code).toBe(0);
  return out.split("\n").filter(Boolean);
}
const state = async (number: string) => (await jobs()).find((line) => line.startsWith(number + "  "))?.split("  ")[1];
const remove = (...options: string[]) => rig.alr("controllers", rig.address, "--remove", other.id, ...options);

/** The Jobs with a holder: the result is its last file. */
function holders() {
  const folder = join(rig.target, "jobs");
  return readdirSync(folder).filter((name) => existsSync(join(folder, name, "info")) && !existsSync(join(folder, name, "result")));
}
async function until(ready: () => boolean | Promise<boolean>, limit = 20_000) {
  const end = Date.now() + limit;
  while (!(await ready())) {
    if (Date.now() > end) throw new Error("It did not occur in time.");
    await Bun.sleep(50);
  }
}
function runs(pid: number) {
  try {
    return process.kill(pid, 0);
  } catch {
    return false;
  }
}
/** A Job with a child process and a grandchild. */
async function startTree() {
  const number = await start([...helper, "tree", "2"]);
  let pids: number[] = [];
  await until(async () => {
    pids = (await rig.alr("job", "read", rig.address, number)).out.trim().split("\n").map(Number);
    return pids.length === 3;
  });
  expect(pids.every(runs)).toBe(true);
  return { number, pids };
}

const name = () => `${hostname()} (${other.id.slice(0, 8)})`;
const removed = () => `The Controller ${hostname()} (${other.id.slice(0, 16)}) has no access now. A person can connect it again with the Tools Password.\n`;
/** The texts have a time in seconds, which is different in each run. */
const timeless = (text: string) => text.replace(/  \d+ s  /g, "  N s  ");

test("a removal shows the Jobs of that Controller that still run, and they continue", async () => {
  const ended = await start([...helper, "exit", "0"]);
  await other.alr("job", "wait", rig.address, ended);
  const mine = await start(waits, rig.env);
  const number = await start(waits);
  const answer = await remove();
  expect({ ...answer, out: timeless(answer.out) }).toEqual({ code: 0, err: "", out: removed() +
    `Its Jobs still run. "alr job stop ${rig.address} <job>" stops one:\n${number}  runs  N s  ${name()}  ${waits.join(" ")}\n` });
  expect(await state(number)).toBe("runs");
  expect(await state(mine)).toBe("runs");
  expect((await other.alr("ping", rig.address)).code).toBe(255);
});

test("--stop-jobs stops the Jobs of that Controller with their child processes, and no other Job", async () => {
  const mine = await start(waits, rig.env);
  const { number, pids } = await startTree();
  const second = await start(waits);
  const answer = await remove("--stop-jobs");
  const command = (await jobs()).find((line) => line.startsWith(number + "  "))!.split("  ").at(-1);
  expect({ ...answer, out: timeless(answer.out) }).toEqual({ code: 0, err: "", out: removed() +
    `Its Jobs ended:\n${number}  was stopped  N s  ${name()}  ${command}\n${second}  was stopped  N s  ${name()}  ${waits.join(" ")}\n` });
  await until(() => !pids.some(runs));
  expect(await state(mine)).toBe("runs");
  trust(other);
  expect((await remove("--stop-jobs")).out).toEndWith(" has no access now. A person can connect it again with the Tools Password.\nNo Job of it ran.\n");
});

test("the JSON object has the Jobs as an array", async () => {
  const number = Number(await start(waits));
  const row = { job: number, seconds: expect.any(Number), command: waits.join(" "), controller: hostname(), controllerId: other.id.slice(0, 8), own: false };
  const json = async (...options: string[]) => JSON.parse((await rig.alr("--json", "controllers", rig.address, "--remove", other.id, ...options)).out);
  expect(await json()).toMatchObject({ exitCode: 0, error: null,
    data: { name: hostname(), id: other.id, jobs: [{ ...row, state: "runs", jobExitCode: null }] } });
  trust(other);
  expect(await json("--stop-jobs")).toMatchObject({ exitCode: 0, error: null, data: { jobs: [{ ...row, state: "stopped", jobExitCode: expect.any(Number) }] } });
  trust(other);
  expect((await json()).data.jobs).toEqual([]);
});

test("a Controller that removes itself sees its Jobs, and --stop-jobs stops them", async () => {
  const number = await start(waits);
  const left = `This Controller has no access to ${rig.address} now. Other Controllers have access, so the Target Tool stays.\n`;
  const shown = await other.alr("remove", rig.address);
  expect({ ...shown, out: timeless(shown.out) }).toEqual({ code: 0, err: "", out: left +
    `Its Jobs still run. Another Controller or a person at the Target can stop them:\n${number}  runs  N s  this Controller  ${waits.join(" ")}\n` });
  expect(await state(number)).toBe("runs");
  expect(readFileSync(join(other.env.ALR_STATE_DIR!, "trusted_targets"), "utf8")).toBe("");

  trust(other);
  const { number: tree, pids } = await startTree();
  const stopped = JSON.parse((await other.alr("--json", "remove", rig.address, "--stop-jobs")).out);
  expect(stopped).toMatchObject({ exitCode: 0, data: { toolRemoved: 0, jobs: [{ job: Number(number), state: "stopped", own: true }, { job: Number(tree), state: "stopped", own: true }] } });
  await until(() => !pids.some(runs));
  expect(readFileSync(join(other.env.ALR_STATE_DIR!, "trusted_targets"), "utf8")).toBe("");
  expect((await other.alr("ping", rig.address)).code).toBe(255);
});

test("the last Controller of a Target Tool without the Setup Kit can stop its Jobs too", async () => {
  await remove();
  const number = await start(waits, rig.env);
  const { code, out } = await rig.alr("remove", rig.address, "--stop-jobs");
  expect(code).toBe(0);
  expect(out).toContain("so stop it by hand.\nIts Jobs ended:\n" + number + "  was stopped  ");
});

/** The field with the key of the Controller is the first one of the file. An older Target Tool possibly did not write it. */
async function forgetController(number: string) {
  await rig.alr("stop");
  await rig.stopTarget();
  const file = join(rig.target, "jobs", number, "info");
  const info = readFileSync(file);
  expect([...info.subarray(0, 3)]).toEqual([1, 0, 32]);
  writeFileSync(file, info.subarray(35));
  await rig.startTarget();
}

test("a Job with no record of its Controller has an unknown Controller, and only \"alr job stop\" stops it", async () => {
  const number = await start(waits);
  await forgetController(number);
  expect((await jobs())[0]).toMatch(new RegExp(`^${number}  runs  \\d+ s  unknown Controller  `));
  const list = JSON.parse((await rig.alr("--json", "job", "list", rig.address)).out);
  expect(list.data.jobs).toMatchObject([{ job: Number(number), controller: null, controllerId: null, own: false }]);
  const answer = await remove("--stop-jobs");
  expect({ ...answer, out: timeless(answer.out) }).toEqual({ code: 0, err: "", out: removed() +
    `No Job of it ran.\nThe Controller of these Jobs is not known, and they still run:\n${number}  runs  N s  unknown Controller  ${waits.join(" ")}\n` });
  expect((await rig.alr("job", "stop", rig.address, number)).code).toBe(0);
});

test("after a restart of the Target Tool, the Jobs of each Controller are still known", async () => {
  const number = await start(waits);
  await rig.alr("stop");
  await other.alr("stop");
  await rig.stopTarget();
  await rig.startTarget();
  expect((await remove("--stop-jobs")).out).toContain(`\n${number}  was stopped  `);
});

test("a command that becomes a Job during the removal does not continue", async () => {
  // The change comes after 1 s. Each try removes the access at another moment near it. The request needs some time too.
  for (const wait of [860, 880, 900, 920, 1000]) {
    const child = Bun.spawn([rig.cli, "run", rig.address, "--limit", "1", "--exec", ...helper, "tree", "1"], {
      env: { ...process.env, ...other.env }, stdin: "ignore", stdout: "pipe", stderr: "ignore" });
    let text = "";
    const all = (async () => {
      for await (const part of child.stdout) text += new TextDecoder().decode(part);
    })();
    await until(() => text.split("\n").length === 3);
    await Bun.sleep(wait);
    expect((await remove("--stop-jobs")).code).toBe(0);
    await Promise.all([child.exited, all]);
    const pids = text.trim().split("\n").map(Number);
    await until(() => !pids.some(runs));
    expect((await jobs()).filter((line) => line.includes("  runs  "))).toEqual([]);
    trust(other);
  }
}, 60_000);

test("a Job that ends during the removal is no error", async () => {
  for (const wait of [0, 20, 40, 60, 80]) {
    const number = await start(waits);
    const end = other.alr("job", "send", rig.address, number, "--end");
    await Bun.sleep(wait);
    const answer = await remove("--stop-jobs");
    expect(answer).toMatchObject({ code: 0, err: "" });
    await end;
    expect(answer.out).not.toContain("  runs  ");
    expect(await state(number)).not.toBe("runs");
    trust(other);
  }
}, 60_000);

test("wrong arguments remove nothing", async () => {
  for (const args of [["controllers", rig.address, "--stop-jobs"], ["controllers", rig.address, "--remove", other.id, "--stop"],
    ["controllers", rig.address, "--remove", "--stop-jobs"], ["remove", rig.address, "--stop"], ["remove", rig.address, "--stop-jobs", "x"]]) {
    const wrong = await rig.alr(...args);
    expect(wrong.code).toBe(255);
    expect(wrong.out).toBe("");
  }
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  const key = [...Buffer.from(other.id, "hex")];
  const client = await Client.connect(rig.endpoint);
  client.send(hello());
  for (const [index, [operation, bytes]] of ([[46, [...key, 2]], [46, [...key, 1, 0]], [48, [2]], [48, [1, 0]]] as [number, number[]][]).entries()) {
    client.send(open(index + 1, operation, rig.address, new Uint8Array(bytes)));
    const answer = await client.next((packet) => packet.type === Type.result);
    expect(result(answer!)).toEqual({ status: 2, code: 0, text: "The arguments of the request are wrong." });
  }
  client.close();
  expect((await other.alr("ping", rig.address)).code).toBe(0);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});
