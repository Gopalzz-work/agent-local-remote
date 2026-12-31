import { afterEach, beforeEach, expect, test } from "bun:test";
import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync, realpathSync, rmSync, statSync, writeFileSync } from "node:fs";
import { hostname, userInfo } from "node:os";
import { join } from "node:path";
import { Client, hello, open, result, Type } from "./broker_client";
import { Gate, Rig, run } from "./rig";

const windows = process.platform === "win32";
const helper = [process.execPath, join(import.meta.dir, "fixtures", "program.ts")];

/** A small program that waits for its input. */
const waits = windows ? ["findstr", "x"] : ["cat"];

let rig: Rig;
let gate: Gate | undefined;
let running = true;
beforeEach(async () => {
  rig = await Rig.start();
  running = true;
});
/** No Job and no holder can stay after a test. */
afterEach(async () => {
  gate?.close();
  gate = undefined;
  if (!running) await startTarget();
  for (const line of (await list()).lines) {
    if (line.includes("  runs  ")) await job("stop", line.split(" ")[0]!);
  }
  await until(() => holders().length === 0);
  await rig.stop();
});

const job = (action: string, ...args: string[]) => rig.alr("--full", "job", action, rig.address, ...args);
const json = async (action: string, ...args: string[]) =>
  JSON.parse((await rig.alr("--json", "job", action, rig.address, ...args)).out);
const folder = (number: string) => join(rig.target, "jobs", number);

async function start(...args: string[]) {
  const started = await job("start", ...args);
  expect(started).toEqual({ code: 0, out: expect.stringMatching(/^[1-9][0-9]*\n$/), err: "" });
  return started.out.trim();
}

async function list() {
  const { code, out, err } = await job("list");
  expect(code).toBe(0);
  return { lines: out.split("\n").filter(Boolean), err };
}

async function startTarget() {
  await rig.startTarget();
  running = true;
}

async function stopTarget() {
  running = false;
  await rig.stopTarget();
}

/** The Jobs with a holder: it deletes nothing, but the result is its last file. */
function holders() {
  const jobs = join(rig.target, "jobs");
  return readdirSync(jobs).filter((name) => existsSync(join(jobs, name, "info")) && !existsSync(join(jobs, name, "result")));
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

/** Waits until the output of the Job has this text. */
async function outputHas(number: string, ready: (text: string) => boolean) {
  let text = "";
  await until(async () => ready(text = (await job("read", number)).out));
  return text;
}

// Start, wait, read

test("a Job starts, and its output and exit code are available", async () => {
  const number = await start("--exec", ...helper, "exit", "3");
  expect(await job("wait", number)).toEqual({ code: 3, out: "", err: "" });
  expect(await job("wait", number)).toEqual({ code: 3, out: "", err: "" });
  const second = await start(windows
    ? "[Console]::Out.Write('to out'); [Console]::Error.Write('to err'); exit 255"
    : "printf 'to out'; printf 'to err' >&2; exit 255");
  const read = await job("read", second, "--follow");
  expect(read).toEqual({ code: 255, out: "to out", err: "to err\nnote: The command returned exit code 255 (0xFF).\n" });
});

test("a read continues at a position, and it can follow the Job", async () => {
  const number = await start(windows
    ? "'first'; $null = [Console]::In.ReadLine(); 'second'; $null = [Console]::In.ReadLine(); exit 4"
    : "echo first; read -r line; echo second; read -r line; exit 4");
  expect((await outputHas(number, (text) => text.includes("first"))).trim()).toBe("first");
  const first = await job("read", number);
  const position = /^note: Job \d+ runs\. The next position is (\d+)\.\n$/.exec(first.err)![1]!;
  const again = await job("read", number, "--from", position);
  expect(again).toEqual({ code: 0, out: "", err: first.err });
  const follow = rig.open("job", "read", rig.address, number, "--from", position, "--follow");
  expect((await job("send", number, "x")).code).toBe(0);
  await outputHas(number, (text) => text.includes("second"));
  expect(follow.exitCode).toBeNull();
  expect((await job("send", number, "x")).code).toBe(0);
  expect((await new Response(follow.stdout).text()).trim()).toBe("second");
  expect(await follow.exited).toBe(4);
  const ended = await job("read", number);
  expect(ended.code).toBe(0);
  expect(ended.err).toMatch(/^note: Job \d+ ended with exit code 4\. The next position is \d+\.\n$/);
  // Each other place is not the start of a record.
  expect(await job("read", number, "--from", "1")).toEqual({ code: 255, out: "", err: "error: The position is not correct.\n" });
});

test("a Job has the options of a command, and a failed start leaves nothing", async () => {
  const number = await start("--env", "ALR_A=x y", "--cwd", realpathSync.native(rig.root), windows ? '"$env:ALR_A|$((Get-Location).Path)"' : 'echo "$ALR_A|$(pwd)"');
  expect((await job("read", number, "--follow")).out.trim()).toBe("x y|" + realpathSync.native(rig.root));
  expect(await job("start", "--exec", "alr-no-such-program")).toEqual({
    code: 255, out: "", err: expect.stringMatching(/^error: .*not found.*alr-no-such-program\n$/),
  });
  expect((await list()).lines.length).toBe(1);
  await until(() => readdirSync(join(rig.target, "jobs")).length === 1);
});

const slowStart = join(process.env.ALR_BIN!, "slow_start.so");
test.skipIf(!existsSync(slowStart))("a failed start gives an error also if the start is slow", async () => {
  await stopTarget();
  Object.assign(rig.targetEnv, { LD_PRELOAD: realpathSync(slowStart) });
  await startTarget();
  const missing = { code: 255, out: "", err: expect.stringMatching(/^error: .*not found.*alr-no-such-program\n$/) };
  expect(await job("start", "--exec", "alr-no-such-program")).toEqual(missing);
  expect(await rig.alr("run", rig.address, "--exec", "alr-no-such-program")).toEqual(missing);
  expect((await list()).lines).toEqual([]);
  const number = await start("exit 3");
  expect((await job("wait", number)).code).toBe(3);
});

test("a Job keeps the user account of the commands, and --root", async () => {
  if (!windows) {
    await stopTarget();
    // As in account.test.ts: the holder must also use this account, and it must not give the variable to the command.
    Object.assign(rig.targetEnv, { ALR_ACCOUNT: userInfo().username, HOME: "/wrong" });
    await startTarget();
    const number = await start('echo "$HOME|$ALR_ACCOUNT"');
    expect((await job("read", number, "--follow")).out).toBe(userInfo().homedir + "|\n");
  }
  if (windows || userInfo().uid !== 0) {
    const root = await job("start", "--root", "exit 0");
    expect(root.code).toBe(255);
    expect(root.err).toContain(windows ? "Windows has no root" : "The Target Tool does not run as root");
  }
});

test("a wait can have a limit", async () => {
  const number = await start("--exec", ...helper, "tree", "0");
  expect(await job("wait", number, "--limit", "1")).toEqual({ code: 255, out: "", err: "error: Job " + number + " still runs.\n" });
});

// Input

test("input reaches the Job with no change, and --end closes it", async () => {
  const data = new Uint8Array(3_000_000).map((_, i) => (i * 31 + (i >> 8)) & 0xff);
  const number = await start("--exec", ...helper, "copy");
  for (const part of [data.subarray(0, 1_000_000), data.subarray(1_000_000)]) {
    expect(await rig.alrInput(part, "job", "send", rig.address, number, "--stdin")).toEqual({ code: 0, out: "", err: "" });
  }
  expect((await list()).lines[0]).toContain("  runs  ");
  expect(await job("send", number, "--end")).toEqual({ code: 0, out: "", err: "" });
  const read = await job("read", number, "--follow");
  expect(read.out).toBe(data.length + " " + createHash("sha256").update(data).digest("hex") + "\n");
  expect(await job("send", number, "x")).toEqual({ code: 255, out: "", err: "error: The Job is over.\n" });
});

test("a Job can end with the last byte of its input", async () => {
  for (let i = 0; i < 20; i++) {
    const number = await start(...(windows ? ["--shell", "cmd", "set /p x= & exit 5"] : ["read -r x; exit 5"]));
    expect(await job("send", number, "x")).toEqual({ code: 0, out: "", err: "" });
    expect((await job("wait", number)).code).toBe(5);
  }
});

// The Job continues

const steps = windows
  ? "'one'; $null = [Console]::In.ReadLine(); 'two'; exit 7"
  : "echo one; read -r line; echo two; exit 7";

test("a Job continues after a lost connection", async () => {
  gate = new Gate(rig.port);
  const started = await rig.alr("job", "start", gate.address, steps);
  const number = started.out.trim();
  const follow = rig.open("job", "read", gate.address, number, "--follow");
  await outputHas(number, (text) => text.includes("one"));
  gate.block();
  expect(await follow.exited).toBe(255);
  expect((await list()).lines[0]).toContain("  runs  ");
  expect((await job("send", number, "x")).code).toBe(0);
  const read = await job("read", number, "--follow");
  expect(read.code).toBe(7);
  expect(read.out.split(/\r?\n/)).toEqual(["one", "two", ""]);
});

test("a Job continues after the Target Tool stops, and a new one finds it", async () => {
  const number = await start(steps);
  const ended = await start("--exec", ...helper, "lines", "2000");
  expect((await job("wait", ended)).code).toBe(0);
  await outputHas(number, (text) => text.includes("one"));
  await stopTarget();
  await startTarget();
  expect((await list()).lines.map((line) => line.replace(/  \d+ s  .*/, ""))).toEqual([number + "  runs", ended + "  ended with exit code 0"]);
  expect((await job("read", ended)).out.length).toBe(2000 * 64);
  expect((await job("read", number)).out.trim()).toBe("one");
  expect((await job("send", number, "x")).code).toBe(0);
  const read = await job("read", number, "--follow");
  expect(read.code).toBe(7);
  expect(read.out.split(/\r?\n/)).toEqual(["one", "two", ""]);
  // A number is never used again.
  expect(Number(await start("--exec", ...helper, "exit", "0"))).toBeGreaterThan(Number(ended));
});

test("a Job can end while no Target Tool runs", async () => {
  const marker = join(rig.root, "marker");
  const number = await start(windows
    ? "while (!(Test-Path -LiteralPath '" + marker + "')) { Start-Sleep -Milliseconds 100 }; 'done'; exit 9"
    : "while [ ! -e '" + marker + "' ]; do sleep 0.1; done; echo done; exit 9");
  await stopTarget();
  writeFileSync(marker, "");
  await until(() => existsSync(join(folder(number), "result")));
  await startTarget();
  const read = await job("read", number, "--follow");
  expect(read.code).toBe(9);
  expect(read.out.trim()).toBe("done");
});

test("a Job whose holder ended without a result is lost, but its output stays", async () => {
  const number = await start("--exec", ...helper, "lines", "10");
  expect((await job("wait", number)).code).toBe(0);
  await stopTarget();
  const file = join(folder(number), "result");
  const saved = readFileSync(file);
  rmSync(file);
  await startTarget();
  const wait = await job("wait", number);
  expect(wait.code).toBe(255);
  expect(wait.err).toMatch(/^error: The Job did not end normally/);
  expect((await job("read", number)).out.length).toBe(640);
  expect((await list()).lines[0]).toStartWith(number + "  is lost  -  this Controller  ");
  expect((await job("stop", number)).code).toBe(0);
  writeFileSync(file, saved); // For the check after each test.
});

// The list

test("the list shows which Controller started each Job, and each Controller can use each Job", async () => {
  expect(await list()).toEqual({ lines: [], err: "note: The Target has no Jobs.\n" });
  const other = { ALR_STATE_DIR: join(rig.root, "other") };
  const key = (await run("alr-broker", ["key"], other)).out;
  writeFileSync(join(other.ALR_STATE_DIR, "trusted_targets"), readFileSync(join(rig.controller, "trusted_targets")));
  const trusted = join(rig.target, "trusted_controllers");
  writeFileSync(trusted, readFileSync(trusted, "utf8") + key);
  const number = (await run("alr", ["job", "start", rig.address, "--exec", ...waits], other)).out.trim();
  const own = await start(windows ? "exit 0" : "exit  0\n#" + "\u00e4".repeat(300));
  await job("wait", own);
  const { lines } = await list();
  const name = hostname().split(".")[0]!.toLowerCase();
  expect(lines.length).toBe(2);
  expect(lines[0]!.toLowerCase()).toMatch(new RegExp("^" + number + "  runs  \\d+ s  " + name + "\\S* \\(" + key.slice(0, 8) + "\\)  " + waits.join(" ") + "$"));
  expect(lines[1]).toMatch(new RegExp("^" + own + "  ended with exit code 0  \\d+ s  this Controller  exit *0"));
  if (!windows) expect(lines[1]).toMatch(/ #\u00e4+\.\.\.$/);
  expect(await job("stop", number)).toEqual({ code: 0, out: "", err: "note: Job " + number + " was stopped.\n" });
  expect((await run("alr", ["stop"], other)).code).toBe(0);
});

// Stop and limits

test("a stop also stops the child processes", async () => {
  const number = await start("--exec", ...helper, "tree", "2");
  const text = await outputHas(number, (all) => all.split("\n").length > 3);
  const pids = text.trim().split("\n").map(Number);
  expect(pids.length).toBe(3);
  expect(pids.every(runs)).toBe(true);
  expect((await job("stop", number)).code).toBe(0);
  await until(() => !pids.some(runs));
  const wait = await job("wait", number);
  expect(wait.err).toBe("note: Job " + number + " was stopped.\n");
  expect(wait.code).toBe(windows ? 1 : 137);
});

test("32 Jobs run at the same time, and one more gets a clear error", async () => {
  const numbers: string[] = [];
  for (let i = 0; i < 4; i++) {
    numbers.push(...await Promise.all(Array.from({ length: 8 }, () => start("--exec", ...waits))));
  }
  expect(new Set(numbers).size).toBe(32);
  expect((await list()).lines.filter((line) => line.includes("  runs  ")).length).toBe(32);
  expect(await job("start", "--exec", ...waits)).toEqual({
    code: 255, out: "", err: "error: 32 Jobs run on the Target. Stop one, or wait until one ends.\n",
  });
  expect((await job("send", numbers[0]!, "--end")).code).toBe(0);
  expect((await job("wait", numbers[0]!)).code).toBe(windows ? 1 : 0);
  await start("--exec", ...waits);
}, 120_000);

test("after 64 MB of output, only the start and the end remain", async () => {
  const count = 1_500_000; // 96 MB
  const number = await start("--exec", ...helper, "lines", String(count));
  expect((await job("wait", number)).code).toBe(0);
  const size = readdirSync(folder(number)).reduce((sum, name) => sum + statSync(join(folder(number), name)).size, 0);
  expect(size).toBeLessThan(64 * 1024 * 1024 + 10_000);
  expect(size).toBeGreaterThan(58 * 1024 * 1024);
  const read = await job("read", number);
  expect(read.err).toMatch(/^note: About \d+ MB of the output are missing here\.\nnote: Job /);
  const text = read.out;
  expect(text.startsWith("0".repeat(63) + "\n")).toBe(true);
  expect(text.endsWith(String(count - 1).padStart(63, "0") + "\n")).toBe(true);
  // The first 30 MB and the last 25 MB have each line.
  for (const line of [0, 1, 250_000, 491_000]) expect(Number(text.slice(line * 64, line * 64 + 63))).toBe(line);
  for (const line of [1, 100_000, 400_000]) expect(Number(text.slice(-line * 64, -1).slice(0, 63))).toBe(count - line);
}, 120_000);

test("the oldest Jobs that ended are deleted", async () => {
  const numbers: string[] = [];
  for (let i = 0; i < 34; i++) numbers.push(await start("--exec", ...(windows ? ["whoami"] : ["true"])));
  for (const number of numbers.slice(2)) expect((await job("wait", number)).code).toBe(0);
  await until(async () => (await list()).lines.length === 32);
  expect((await job("read", numbers[0]!)).err).toBe("error: The Target has no Job " + numbers[0] + ".\n");
  expect(existsSync(folder(numbers[0]!))).toBe(false);
}, 120_000);

// JSON and log

test("each command has JSON values, and the log has the Target", async () => {
  const started = await json("start", ...(windows ? ["[Console]::Out.Write('x'); exit 6"] : ["printf x; exit 6"]));
  expect(started).toMatchObject({ exitCode: 0, error: null, data: { job: 1 } });
  expect(await json("wait", "1")).toMatchObject({ exitCode: 6, error: null, data: { job: 1, state: "ended", jobExitCode: 6 } });
  const read = await json("read", "1");
  expect(read).toMatchObject({ exitCode: 0, error: null, stdout: "x", data: { state: "ended", jobExitCode: 6 } });
  expect(await json("read", "1", "--from", String(read.data.position), "--follow")).toMatchObject({ exitCode: 6, stdout: "" });
  const waiting = (await json("start", "--exec", ...waits)).data.job;
  const running = await json("read", String(waiting));
  expect(running.data).toMatchObject({ job: waiting, state: "runs" });
  expect(running.data).not.toHaveProperty("jobExitCode");
  expect(await json("send", String(waiting), "a line")).toMatchObject({ exitCode: 0, error: null });
  expect(await json("stop", String(waiting))).toMatchObject({ exitCode: 0, data: { state: "stopped" } });
  const all = await json("list");
  expect(all.stdout.split("\n").length).toBe(3);
  const common = { seconds: expect.any(Number), own: true, controller: hostname(), controllerId: expect.stringMatching(/^[0-9a-f]{8}$/) };
  expect(all.data).toEqual({ count: 2, jobs: [
    { job: 1, state: "ended", jobExitCode: 6, command: expect.stringContaining("exit 6"), ...common },
    { job: waiting, state: "stopped", jobExitCode: expect.any(Number), command: waits.join(" "), ...common },
  ] });
  expect(await json("wait", "99")).toMatchObject({ exitCode: 255, error: "The Target has no Job 99.", data: {} });
  const folder = join(rig.controller, "log");
  const log = readFileSync(join(folder, readdirSync(folder)[0]!), "utf8");
  expect(log).toContain("\t" + rig.address + "\tjob wait\t6\n");
  expect(log).not.toContain("a line");
});

// Wrong use

test("wrong arguments print the usage", async () => {
  for (const args of [["list"], ["list", rig.address, "x"], ["start", rig.address], ["start", rig.address, "--stdin", "x"],
    ["read", rig.address], ["read", rig.address, "0"], ["read", rig.address, "1", "--from"], ["wait", rig.address, "1", "--limit", "0"],
    ["send", rig.address, "1"], ["send", rig.address, "1", "x", "--stdin"], ["stop", rig.address, "x"]]) {
    const wrong = await rig.alr("job", ...args);
    expect(wrong.code).toBe(255);
    expect(wrong.err).toStartWith("usage: alr job start <target>");
  }
  for (const action of ["read", "wait", "stop"]) {
    expect((await job(action, "5")).err).toBe("error: The Target has no Job 5.\n");
  }
});

test("the Target Tool refuses arguments that are wrong", async () => {
  const number = Number(await start("--exec", ...helper, "exit", "0"));
  await job("wait", String(number));
  const wrong: [number, number[]][] = [
    [20, []], [20, [5, 65]], [20, [0]], [20, [0, 99, 0, 1, 65]], [20, [200, ...Array(200).fill(65), 1, 0, 1, 65]], [21, [1]],
    [22, [0, 0, 0, number]], [22, [0, 0, 0, number, 2, 0, 0, 0, 0, 0, 0, 0, 0]], [23, [0, 0, 0, number]],
    [24, [0, 0, 0, number, 2]], [25, [0, 0, 0, number, 0]],
  ];
  const client = await Client.connect(rig.endpoint);
  client.send(hello());
  for (const [index, [operation, bytes]] of wrong.entries()) {
    client.send(open(index + 1, operation, rig.address, new Uint8Array(bytes)));
    const answer = await client.next((packet) => packet.type === Type.result);
    expect(result(answer!)).toEqual({ status: 2, code: 0, text: "The arguments of the request are wrong." });
  }
  client.close();
  expect((await job("wait", String(number))).code).toBe(0);
});
