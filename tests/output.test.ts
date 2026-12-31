import { afterEach, beforeEach, expect, test } from "bun:test";
import { existsSync, mkdirSync, readdirSync, readFileSync, statSync, utimesSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Rig } from "./rig";

const windows = process.platform === "win32";
const day = 24 * 60 * 60;

let rig: Rig;
beforeEach(async () => {
  rig = await Rig.start();
});
afterEach(() => rig.stop());

/** Runs JavaScript on the Target. */
const script = (code: string, ...options: string[]) =>
  rig.alr(...options, "run", rig.address, "--exec", process.execPath, "-e", code);
const files = (folder: string) => {
  const path = join(rig.controller, folder);
  return existsSync(path) ? readdirSync(path).map((name) => join(path, name)) : [];
};
const log = () => files("log").map((path) => readFileSync(path, "utf8")).join("");
const lines = (count: number) => Array.from({ length: count }, (_, i) => "line " + i + "\n").join("");
const printLines = (count: number, stream = "stdout") =>
  "await Bun.write(Bun." + stream + ", Array.from({ length: " + count + " }, (_, i) => 'line ' + i + '\\n').join(''))";

/** Only the user account of this test has rights. */
function expectPrivate(path: string) {
  if (!windows) return expect(statSync(path).mode & 0o777).toBe(0o600);
  const list = Bun.spawnSync(["icacls", path]).stdout.toString();
  // One entry: full access for the account that made the file. (OI)(CI) has no effect on a file.
  expect(list.match(/:\([^\r\n]*\)/g)?.map((entry) => entry.replace("(OI)(CI)", ""))).toEqual([":(F)"]);
}

function setAge(path: string, seconds: number) {
  const time = Date.now() / 1000 - seconds;
  utimesSync(path, time, time);
}

// Output limit

test("long output shows its start and its end, and names a file with the full text", async () => {
  const full = lines(20_000);
  const result = await script(printLines(20_000));
  expect(result.code).toBe(0);
  expect(result.err).toBe("");
  expect(result.out.length).toBeLessThan(15_000);
  expect(result.out).toStartWith("line 0\nline 1\n");
  expect(result.out).toEndWith("line 19998\nline 19999\n");
  const match = /\n\[alr: (\d+) bytes are not shown\. The full output is in (.+)\]\n/.exec(result.out)!;
  expect(readFileSync(match[2]!, "utf8")).toBe(full);
  expect(result.out.length - match[0].length + Number(match[1])).toBeWithin(full.length - 1, full.length + 1);
  expectPrivate(match[2]!);
});

test("standard output and standard error have their own limit and file", async () => {
  const result = await script(printLines(5000, "stderr") + "; console.log('short'); process.exit(3)");
  expect(result.code).toBe(3);
  expect(result.out).toBe("short\n");
  const path = /The full output is in (.+)\]/.exec(result.err)![1]!;
  expect(readFileSync(path, "utf8")).toBe(lines(5000));
  expect(files("output")).toEqual([path]);
});

test("output up to the limit is complete and makes no file", async () => {
  const text = "x".repeat(13_999) + "y";
  expect(await script("await Bun.write(Bun.stdout, 'x'.repeat(13999) + 'y')")).toEqual({ code: 0, out: text, err: "" });
  expect(files("output")).toEqual([]);
  expect((await script("await Bun.write(Bun.stdout, 'x'.repeat(14001))")).out).toContain("[alr: 1 bytes are not shown.");
});

test("a cut does not divide a character", async () => {
  for (const start of ["", "a", "ab", "abc"]) {
    const { out } = await script("await Bun.write(Bun.stdout, '" + start + "' + '\u{1f600}'.repeat(20000))");
    expect(out).not.toContain("\ufffd");
    expect(out).toMatch(/^[abc]*(\u{1f600})+\n\[alr: [^\n]+\]\n(\u{1f600})+$/u);
  }
});

test("--full prints all output and makes no file", async () => {
  expect(await script(printLines(20_000), "--full")).toEqual({ code: 0, out: lines(20_000), err: "" });
  expect(files("output")).toEqual([]);
});

test("the note about a remote 255 stays the last line after cut output", async () => {
  const { err, code } = await script("await Bun.write(Bun.stderr, 'x'.repeat(50000)); process.exit(255)");
  expect(code).toBe(255);
  expect(err).toEndWith("x\nnote: The command returned exit code 255 (0xFF).\n");
});

test("the command continues if its full output cannot be saved", async () => {
  writeFileSync(join(rig.controller, "output"), "not a folder");
  const result = await script(printLines(5000) + "; process.exit(4)");
  expect(result.code).toBe(4);
  expect(result.out).toContain("bytes are not shown. The full output was not saved.]\n");
  expect(result.out).toEndWith("line 4999\n");
});

test("the next command deletes full output after 1 day", async () => {
  await script(printLines(5000));
  await script(printLines(5000));
  const [old, young] = files("output");
  setAge(old!, day + 60);
  setAge(young!, day - 3600);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(files("output")).toEqual([young!]);
});

// JSON

const json = async (...args: string[]) => {
  const result = await rig.alr("--json", ...args);
  expect(result.err).toBe("");
  expect(result.out).toMatch(/^[^\n]+\n$/);
  return { code: result.code, value: JSON.parse(result.out) };
};
const empty = {
  error: null, data: {}, stdout: "", stdoutCut: false, stdoutFile: null, stderr: "", stderrCut: false, stderrFile: null,
};

test("run gives its output and exit code as JSON", async () => {
  const text = "\u00e4 \u{1f600} \" \\ \t \u0001 \r\n";
  const code = "await Bun.write(Bun.stdout, " + JSON.stringify(text) + "); await Bun.write(Bun.stderr, 'e'); process.exit(7)";
  expect(await json("run", rig.address, "--exec", process.execPath, "-e", code)).toEqual({
    code: 7, value: { ...empty, exitCode: 7, stdout: text, stderr: "e" },
  });
});

test("bytes that are not UTF-8 give correct JSON", async () => {
  const bytes = [0x61, 0xff, 0xc3, 0x28, 0xed, 0xa0, 0x80, 0xc0, 0xaf, 0xe2, 0x82];
  const code = "await Bun.write(Bun.stdout, new Uint8Array(" + JSON.stringify(bytes) + "))";
  const { value } = await json("run", rig.address, "--exec", process.execPath, "-e", code);
  expect(value.stdout).toMatch(/^a\ufffd+\(\ufffd+$/);
});

test("JSON tells a remote 255 from an error of alr", async () => {
  const run = (...args: string[]) => json("run", rig.address, "--exec", ...args);
  expect(await run(process.execPath, "-e", "process.exit(255)")).toEqual({ code: 255, value: { ...empty, exitCode: 255 } });
  const own = await run("alr-no-such-program");
  expect(own.code).toBe(255);
  expect(own.value).toMatchObject({ exitCode: 255, error: expect.stringMatching(/^[^\n]*alr-no-such-program$/) });
});

test("long output is cut in JSON too, and a member names the file", async () => {
  const { value } = await json("run", rig.address, "--exec", process.execPath, "-e", printLines(5000));
  expect(value).toMatchObject({ exitCode: 0, stdoutCut: true, stderrCut: false, stderrFile: null });
  expect(value.stdout.length).toBeLessThan(15_000);
  expect(readFileSync(value.stdoutFile, "utf8")).toBe(lines(5000));
});

test("the other commands and wrong arguments give JSON", async () => {
  const ping = (await json("ping", rig.address, "--bytes", "5")).value;
  expect(ping).toMatchObject({ exitCode: 0, error: null, data: { milliseconds: expect.any(Number), bytes: 5 } });
  expect((await json("ping")).value).toMatchObject({ exitCode: 255, error: expect.stringMatching(/^usage: alr ping/) });
  expect((await json("stop")).value).toEqual({ ...empty, exitCode: 0, stdout: "The Broker stopped.\n" });
});

test("--json and --full together give an error", async () => {
  const result = await rig.alr("--json", "--full", "ping", rig.address);
  expect(result).toMatchObject({ code: 255, out: "", err: expect.stringMatching(/^error: --json and --full cannot/) });
});

// Log

test("the log has the time, Target, command and exit code, and nothing else", async () => {
  await rig.alrInput("secret-input", "run", rig.address, "--stdin", "--env", "A=secret-env", "--exec",
    process.execPath, "-e", "console.log('secret-output'); process.exit(3)");
  await rig.alr("ping", "not-an-ip");
  await rig.alr("run", "echo secret-command");
  await rig.alr("stop");
  const entries = log().trimEnd().split("\n").map((line) => line.split("\t"));
  expect(entries.map(([, , target, command, state]) => [target, command, state])).toEqual([
    [rig.address, "run", "started"], [rig.address, "run", "3"],
    ["not-an-ip", "ping", "started"], ["not-an-ip", "ping", "255"],
    ["?", "run", "started"], ["?", "run", "255"],
    ["-", "stop", "started"], ["-", "stop", "0"],
  ]);
  for (const entry of entries) {
    expect(entry.length).toBe(5);
    expect(Math.abs(Date.parse(entry[0]!) - Date.now())).toBeLessThan(10 * 60_000);
  }
  for (let i = 0; i < entries.length; i += 2) expect(entries[i]![1]).toBe(entries[i + 1]![1]!);
  expect(log()).not.toContain("secret");
});

test("commands that run at the same time write complete entries", async () => {
  await Promise.all(Array.from({ length: 12 }, () => rig.alr("ping", rig.address)));
  const entries = log().trimEnd().split("\n");
  expect(entries.length).toBe(24);
  for (const entry of entries) expect(entry).toMatch(/^\S+Z\t\d+\t127\.0\.0\.1:\d+\tping\t(started|0)$/);
});

test("a command that was stopped from outside is in the log", async () => {
  const child = rig.open("run", rig.address, "--stdin", "--exec", process.execPath, "-e", "console.log('x'); await Bun.sleep(60000)");
  await child.stdout.getReader().read();
  child.kill();
  await child.exited;
  expect(log()).toMatch(/\trun\tstarted\n$/);
});

test("only the person can read the log, also in a folder with more rights", async () => {
  mkdirSync(join(rig.controller, "log"));
  await rig.alr("ping", rig.address);
  expect(files("log").length).toBeGreaterThan(0);
  files("log").forEach(expectPrivate);
});

test("log entries are deleted after 30 days", async () => {
  await rig.alr("ping", rig.address);
  const old = join(rig.controller, "log", "2020-01-01.log");
  const young = join(rig.controller, "log", "2020-01-02.log");
  writeFileSync(old, "old\n");
  writeFileSync(young, "young\n");
  setAge(old, 30 * day + 60);
  setAge(young, 30 * day - 3600);
  await rig.alr("ping", rig.address);
  expect(existsSync(old)).toBe(false);
  expect(readFileSync(young, "utf8")).toBe("young\n");
});

test("a command runs with a warning if the log cannot be written", async () => {
  writeFileSync(join(rig.controller, "log"), "not a folder");
  const result = await rig.alr("ping", rig.address);
  expect(result.code).toBe(0);
  expect(result.err).toBe("warning: The log cannot be written.\n");
});
