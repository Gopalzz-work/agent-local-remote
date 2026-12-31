// A command that runs longer than its limit becomes a Job.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { createHash } from "node:crypto";
import { existsSync, readdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Gate, Rig } from "./rig";

const windows = process.platform === "win32";
const helper = [process.execPath, join(import.meta.dir, "fixtures", "program.ts")];

let rig: Rig;
let gate: Gate | undefined;
beforeEach(async () => {
  rig = await Rig.start();
});
/** No Job and no holder can stay after a test. */
afterEach(async () => {
  gate?.close();
  gate = undefined;
  for (const line of await list()) {
    if (line.includes("  runs  ")) await job("stop", line.split(" ")[0]!);
  }
  await until(() => folders().every((name) => !has(name, "info") || has(name, "result")));
  await rig.stop();
});

const run = (...args: string[]) => rig.alr("--full", "run", rig.address, ...args);
const job = (action: string, ...args: string[]) => rig.alr("--full", "job", action, rig.address, ...args);
const list = async () => (await job("list")).out.split("\n").filter(Boolean);
const folders = () => readdirSync(join(rig.target, "jobs"));
const has = (name: string, file: string) => existsSync(join(rig.target, "jobs", name, file));
/** One process can wait for the next command. Its folder has no output. */
const onlySpare = () => folders().length <= 1 && !folders().some((name) => has(name, "0"));

async function until(ready: () => boolean | Promise<boolean>, limit = 30_000) {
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

/** Waits for a file, so that the test selects when the command continues. */
const waitFor = (path: string) => windows
  ? "while (!(Test-Path -LiteralPath '" + path + "')) { Start-Sleep -Milliseconds 50 }"
  : "while [ ! -e '" + path + "' ]; do sleep 0.05; done";

/** The number and the position from the message about the new Job. */
function becameJob(result: { code: number | null; err: string }, seconds: number) {
  expect(result.code).toBe(255);
  const match = new RegExp("(?:^|\\n)error: The command still runs after " + seconds + " s\\. It is now Job (\\d+)\\. "
    + "Continue with: alr job read \\S+ (\\d+) --from (\\d+) --follow\\n$").exec(result.err);
  if (!match) throw new Error("No Job: " + JSON.stringify(result));
  expect(match[2]).toBe(match[1]!);
  return { number: match[1]!, position: match[3]! };
}

test("a command becomes a Job after its limit, and no output is lost", async () => {
  const marker = join(rig.root, "marker");
  const first = await run("--limit", "2", windows
    ? "'one'; [Console]::Error.WriteLine('problem'); " + waitFor(marker) + "; 'two'; exit 7"
    : "echo one; echo problem >&2; " + waitFor(marker) + "; echo two; exit 7");
  const { number, position } = becameJob(first, 2);
  expect((await list())[0]).toMatch(new RegExp("^" + number + "  runs  \\d+ s  this Controller  "));
  writeFileSync(marker, "");
  const rest = await job("read", number, "--from", position, "--follow");
  expect(rest.code).toBe(7);
  // On a slow PC, the first line can come after the change.
  const all = await job("read", number, "--follow");
  expect(all.out.split(/\r?\n/)).toEqual(["one", "two", ""]);
  expect(all.err.trim()).toBe("problem");
  expect(first.out + rest.out).toBe(all.out);
  expect(first.err.slice(0, first.err.indexOf("error: ")) + rest.err).toBe(all.err);
  expect(await job("wait", number)).toEqual({ code: 7, out: "", err: "" });
});

test("without a limit, a command becomes a Job after 2 minutes", async () => {
  const start = Date.now();
  const child = rig.open("run", rig.address, "--exec", ...helper, "tree", "0");
  const early = await Promise.race([child.exited, Bun.sleep(110_000).then(() => "runs")]);
  expect(early).toBe("runs");
  const err = await new Response(child.stderr).text();
  becameJob({ code: await child.exited, err }, 120);
  expect(Date.now() - start).toBeGreaterThan(119_000);
}, 200_000);

test("a fast stream of output continues with no gap at the change", async () => {
  // The command writes all the time, so the change comes in the middle of its output.
  const code = "let i = 0; const end = Date.now() + 8000; while (Date.now() < end) { let t = ''; " +
    "for (let k = 0; k < 50; k++) t += String(i++).padStart(63, '0') + '\\n'; await Bun.write(Bun.stdout, t); await Bun.sleep(1); }";
  const first = await run("--limit", "4", "--exec", process.execPath, "-e", code);
  const { number, position } = becameJob(first, 4);
  const rest = await job("read", number, "--from", position, "--follow");
  expect(rest.code).toBe(0);
  expect(first.out.length).toBeGreaterThan(0);
  expect(rest.out.length).toBeGreaterThan(0);
  const lines = (first.out + rest.out).split("\n");
  expect(lines.pop()).toBe("");
  expect(lines.findIndex((line, index) => line.length !== 63 || Number(line) !== index)).toBe(-1);
  expect((await job("read", number)).out).toBe(first.out + rest.out);
});

test("after the change, a lost connection does not stop the work", async () => {
  gate = new Gate(rig.port);
  const marker = join(rig.root, "marker");
  const first = await rig.alr("run", gate.address, "--limit", "1", windows
    ? "'one'; " + waitFor(marker) + "; 'two'; exit 4" : "echo one; " + waitFor(marker) + "; echo two; exit 4");
  const { number, position } = becameJob(first, 1);
  const follow = rig.open("job", "read", gate.address, number, "--from", position, "--follow");
  gate.block();
  expect(await follow.exited).toBe(255);
  // Also not a new Target Tool.
  await rig.stopTarget();
  await rig.startTarget();
  writeFileSync(marker, "");
  const rest = await job("read", number, "--from", position, "--follow");
  expect(rest.code).toBe(4);
  expect((first.out + rest.out).split(/\r?\n/)).toEqual(["one", "two", ""]);
});

test("input that came before the change is not lost, and the Job can get more", async () => {
  // The command reads nothing until the marker is there, so the input waits in alr.
  const marker = join(rig.root, "marker");
  const data = new Uint8Array(100_000).map((_, i) => (i * 31 + (i >> 8)) & 0xff);
  const code = "while (!(await Bun.file(" + JSON.stringify(marker) + ").exists())) await Bun.sleep(50); process.argv.splice(1, 0, 'x'); await import("
    + JSON.stringify(helper[1]) + ");";
  const child = rig.open("run", rig.address, "--limit", "1", "--stdin", "--exec", process.execPath, "-e", code, "copy");
  child.stdin.write(data);
  await child.stdin.flush();
  const err = await new Response(child.stderr).text();
  const { number } = becameJob({ code: await child.exited, err: err.replace(" Its input is still open.", "") }, 1);
  expect(err).toContain(" Its input is still open.");
  writeFileSync(marker, "");
  expect(await job("send", number, "more", "--end")).toEqual({ code: 0, out: "", err: "" });
  const all = Buffer.concat([data, Buffer.from("more\n")]);
  const read = await job("read", number, "--follow");
  expect(read.out).toBe(all.length + " " + createHash("sha256").update(all).digest("hex") + "\n");
});

test("a normal command leaves nothing on the Target and is not in the list", async () => {
  for (const args of [["exit 3"], ["--exec", "alr-no-such-program"], ["--limit", "4000000", "exit 0"]]) await run(...args);
  const child = rig.open("run", rig.address, "--exec", ...helper, "tree", "0");
  await child.stdout.getReader().read();
  expect(await list()).toEqual([]);
  child.kill();
  await child.exited;
  await until(onlySpare);
});

test("the process that waits for the next command ends with the Target Tool, also during its start", async () => {
  for (let i = 0; i < 12; i++) {
    await run("exit 0");
    await Bun.sleep(i * 5); // The Target Tool ends at different moments of that start.
    await rig.stopTarget();
    await rig.startTarget(); // It deletes each folder with no process.
    await until(() => folders().length === 0, 8_000);
  }
}, 120_000);

test("before the change, a lost connection and the end of the Target Tool stop all processes", async () => {
  gate = new Gate(rig.port);
  for (const [address, lose] of [[gate.address, () => gate!.block()], [rig.address, () => rig.stopTarget()]] as const) {
    const child = rig.open("run", address, "--exec", ...helper, "tree", "2");
    const reader = child.stdout.getReader();
    let text = "";
    while (text.split("\n").length < 4) text += new TextDecoder().decode((await reader.read()).value);
    const pids = text.trim().split("\n").map(Number);
    await lose();
    expect(await child.exited).toBe(255);
    await until(() => !pids.some(runs));
  }
  await rig.startTarget();
  await until(onlySpare);
});

test("with 32 Jobs a command continues, and it becomes a Job when there is a place", async () => {
  const numbers: string[] = [];
  const waits = windows ? ["findstr", "x"] : ["cat"];
  for (let i = 0; i < 4; i++) {
    const started = await Promise.all(Array.from({ length: 8 }, () => job("start", "--exec", ...waits)));
    numbers.push(...started.map((result) => result.out.trim()));
  }
  expect(numbers.every((number) => /^\d+$/.test(number))).toBe(true);
  const child = rig.open("run", rig.address, "--limit", "1", "--exec", ...helper, "tree", "0");
  await child.stdout.getReader().read();
  await Bun.sleep(3000);
  expect(child.exitCode).toBeNull();
  await job("stop", numbers[0]!);
  const err = await new Response(child.stderr).text();
  expect(err).toStartWith("note: The command runs longer than its limit, but it cannot become a Job, because too many Jobs run on the Target. " +
    "It stops if alr or the connection stops. It becomes a Job when another Job ends.\nerror: The command still runs after 1 s. It is now Job ");
  expect(await child.exited).toBe(255);
}, 120_000);

test("a command that gets input all the time does not become a Job, and alr says it one time", async () => {
  const child = rig.open("run", rig.address, "--limit", "1", "--stdin", "--exec", ...helper, "copy");
  const sends = setInterval(() => {
    child.stdin.write("x");
    void child.stdin.flush();
  }, 500);
  await Bun.sleep(9000);
  expect(child.exitCode).toBeNull();
  clearInterval(sends);
  child.stdin.end();
  const err = await new Response(child.stderr).text();
  await child.exited;
  expect(err).toStartWith("note: The command runs longer than its limit, but it cannot become a Job, because its input continues. " +
    "It stops if alr or the connection stops. It becomes a Job when its input ends or stops for 5 s.\n");
  // After the end of the input, the command ends, or it becomes a Job first.
  expect(err.match(/note: The command runs longer/g)).toHaveLength(1);
}, 60_000);

test("the JSON output has the Job and the position", async () => {
  const result = JSON.parse((await rig.alr("--json", "run", rig.address, "--limit", "1", "--exec", ...helper, "tree", "0")).out);
  expect(result).toMatchObject({ exitCode: 255, data: { state: "runs" } });
  expect(result.error).toStartWith("The command still runs after 1 s. It is now Job " + result.data.job + ".");
  // On a slow PC, the output can come after the change.
  const number = String(result.data.job);
  await until(async () => (await job("read", number)).out.includes("\n"));
  const read = await job("read", number, "--from", String(result.data.position));
  expect(result.stdout + read.out).toBe((await job("read", number)).out);
});

test("the message has the name of the Target if the agent used it, and the command in it works", async () => {
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect((await rig.alr("name", rig.address, "board")).code).toBe(0);
  const first = await rig.alr("run", "board", "--limit", "1", windows ? "Start-Sleep 5; 'end'; exit 6" : "sleep 5; echo end; exit 6");
  becameJob(first, 1);
  const next = /Continue with: alr (job read board .*)\n$/.exec(first.err)![1]!;
  const rest = await rig.alr(...next.split(" "));
  expect({ code: rest.code, out: (first.out + rest.out).trim() }).toEqual({ code: 6, out: "end" });
});

test("a wrong limit prints the usage", async () => {
  for (const args of [["--limit"], ["--limit", "0", "x"], ["--limit", "x", "x"], ["--limit", "4000001", "x"]]) {
    const wrong = await run(...args);
    expect(wrong.code).toBe(255);
    expect(wrong.err).toStartWith("usage: alr run <target>");
  }
  const start = await job("start", "--limit", "5", "x");
  expect(start.err).toStartWith("usage: alr job start <target>");
});
