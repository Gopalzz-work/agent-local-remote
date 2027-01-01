import { afterEach, beforeEach, expect, test } from "bun:test";
import { createHash } from "node:crypto";
import { chmodSync, copyFileSync, existsSync, mkdirSync, realpathSync, symlinkSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";
import { Client, hello, open, result, Type } from "./broker_client";
import { Gate, Rig } from "./rig";

const windows = process.platform === "win32";
const helper = [process.execPath, join(import.meta.dir, "fixtures", "program.ts")];

let rig: Rig;
let gate: Gate | undefined;
beforeEach(async () => {
  rig = await Rig.start();
});
afterEach(async () => {
  await rig.stop();
  gate?.close();
  gate = undefined;
});

const shell = (command: string, ...options: string[]) => rig.alr("run", rig.address, ...options, command);
const exec = (...args: string[]) => rig.alr("run", rig.address, "--exec", ...args);

async function until(ready: () => boolean, limit = 10_000) {
  const end = Date.now() + limit;
  while (!ready()) {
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

/** Reads until the condition is true, or to the end. The next call continues after that. */
async function readUntil(reader: { read(): Promise<{ value?: Uint8Array; done: boolean }> }, ready: (text: string) => boolean) {
  const decoder = new TextDecoder();
  let text = "";
  while (!ready(text)) {
    const { value, done } = await reader.read();
    if (done) break;
    text += decoder.decode(value, { stream: true });
  }
  return text;
}

// Output

test("standard output and standard error stay separate", async () => {
  const result = await shell(windows
    ? "[Console]::Out.Write('to out'); [Console]::Error.Write('to err')"
    : "printf 'to out'; printf 'to err' >&2");
  expect(result).toEqual({ code: 0, out: "to out", err: "to err" });
});

test("output appears while the command runs", async () => {
  const live = rig.open("run", rig.address, "--stdin", windows
    ? "[Console]::WriteLine('first'); $null = [Console]::In.ReadLine(); 'last'"
    : "echo first; read -r line; echo last");
  const output = live.stdout.getReader();
  // The command waits for input, so its first line can only arrive while it runs.
  expect((await readUntil(output, (text) => text.includes("\n"))).trim()).toBe("first");
  expect(live.exitCode).toBeNull();
  live.stdin.write("go\n");
  await live.stdin.end();
  expect((await readUntil(output, () => false)).trim()).toBe("last");
  expect(await live.exited).toBe(0);
});

test("large output arrives with no change", async () => {
  const result = await rig.alr("--full", "run", rig.address, "--exec", process.execPath, "-e",
    "const line = 'x'.repeat(99) + '\\n'; for (let i = 0; i < 200; i++) await Bun.write(Bun.stdout, line.repeat(1000));");
  expect(result.code).toBe(0);
  expect(result.out.length).toBe(20_000_000);
});

test("output is UTF-8", async () => {
  const text = "\u00e4\u03a9\u20ac \u65e5\u672c \u{1f600}";
  expect((await shell("echo '" + text + "'")).out.trim()).toBe(text);
  expect(JSON.parse((await exec(...helper, "arguments", text)).out)).toEqual([text]);
  if (windows) {
    expect((await shell("echo " + text, "--shell", "cmd")).out.trim()).toBe(text);
    // A program that uses the code page of its console, also with no shell.
    expect((await exec("cmd.exe", "/d", "/c", "chcp")).out).toContain("65001");
  }
});

const slowStart = join(process.env.ALR_BIN!, "slow_start.so");
test.skipIf(!existsSync(slowStart))("a command can end before the Target Tool knows that it started", async () => {
  await rig.stopTarget();
  rig.targetEnv = { LD_PRELOAD: realpathSync(slowStart) };
  await rig.startTarget();
  for (let i = 0; i < 3; i++) expect(await shell("echo x; echo y >&2; exit 3")).toEqual({ code: 3, out: "x\n", err: "y\n" });
});

// Exit codes

test("alr returns the exit code of the command", async () => {
  for (const code of [0, 1, 2, 7, 254]) {
    expect(await shell("exit " + code)).toEqual({ code, out: "", err: "" });
    expect(await exec(...helper, "exit", String(code))).toEqual({ code, out: "", err: "" });
  }
});

test("the last line on stderr tells a remote 255 from an error of alr", async () => {
  const note = "note: The command returned exit code 255 (0xFF).\n";
  expect(await shell("exit 255")).toEqual({ code: 255, out: "", err: note });
  const open = await shell(windows
    ? "[Console]::Error.Write('error: false'); exit 255"
    : "printf 'error: false' >&2; exit 255");
  expect(open).toEqual({ code: 255, out: "", err: "error: false\n" + note });
  const own = await exec("alr-no-such-program");
  expect(own.code).toBe(255);
  expect(own.err).toMatch(/^error: .*not found.*alr-no-such-program\n$/);
});

test("the shell returns the exit code of a program that it started", async () => {
  const call = (windows ? "& " : "") + helper.map((part) => "'" + part + "'").join(" ") + " exit 5";
  expect((await shell(call)).code).toBe(5);
  expect((await shell(call + "\necho after")).code).toBe(0);
  if (windows) {
    expect((await shell("Get-Item 'C:\\alr-missing'")).code).toBe(1);
    expect((await shell("Get-Item 'C:\\alr-missing' -ErrorAction SilentlyContinue\n'x' # comment")).code).toBe(0);
    const large = await shell("exit -1073741819");
    expect(large.code! & 0xff).toBe(5); // Bun gives only the lowest 8 bits.
    expect(large.err).toBe("note: The command returned exit code 3221225477 (0xC0000005).\n");
  } else {
    expect((await shell("kill -9 $$")).code).toBe(137);
  }
});

// Shell and program

test("the default shell is PowerShell on Windows and bash on Linux", async () => {
  if (windows) expect((await shell("$PSVersionTable.PSEdition")).out.trim()).toBe("Desktop");
  else expect((await shell("echo ${BASH_VERSION:+bash}")).out).toBe("bash\n");
});

test.skipIf(windows)("sh is the default shell if there is no bash", async () => {
  const folder = join(rig.root, "programs");
  mkdirSync(folder);
  symlinkSync("/bin/sh", join(folder, "sh"));
  await rig.stopTarget();
  rig.targetEnv = { PATH: folder };
  await rig.startTarget();
  expect(await shell('echo "$0"')).toEqual({ code: 0, out: "sh\n", err: "" });
});

test("another shell can be selected", async () => {
  if (windows) {
    expect((await shell('echo "a b" %OS% & exit 3', "--shell", "cmd"))).toEqual({ code: 3, out: '"a b" Windows_NT \r\n', err: "" });
    expect((await shell("echo a\necho b", "--shell", "cmd")).err).toMatch(/^error: cmd reads only the first line/);
  } else {
    expect((await shell('echo "$0"', "--shell", "sh")).out).toBe("sh\n");
    expect((await shell('echo "$0"', "--shell", "/bin/bash")).out).toBe("/bin/bash\n");
  }
  expect((await shell("x", "--shell", "alr-no-such-shell")).err).toMatch(/^error: .*not found.*alr-no-such-shell\n$/);
});

const difficult = [
  "", " ", "a b", "tab\there", "line\nend", '"', '""', 'a"b', 'a\\"b', "\\", "\\\\", "a\\", "a b\\", "a b\\\\",
  '\\"', '\\\\"', 'a\\\\\\"b c\\\\', "'", "it's", "%PATH%", "%", "^", "a^b", "&", "a&b|c>d<e", "(x)", "!x!", "$HOME",
  "$(id)", "`id`", "*", "*.ts", "?", "~", "--exec", "--", "-x", "/c", "a=b", ";", "#", "@file", "{a,b}", "\u00e4\u{1f600}",
  "C:\\Program Files\\", "\\\\server\\share\\",
];

test("a program gets each argument with no change", async () => {
  const result = await exec(...helper, "arguments", ...difficult);
  expect(result.err).toBe("");
  expect(JSON.parse(result.out)).toEqual(difficult);
});

test("a shell gets the text of the command with no change", async () => {
  const text = "a \"b\" c\\\" \\\\ %PATH% & | > < ^ ! ` { } ( ) \u00e4 \\";
  const quoted = "'" + text + "'";
  expect((await shell("echo " + quoted)).out.replace(/\r?\n$/, "")).toBe(text);
});

test.skipIf(!windows)("a batch file with no shell is refused", async () => {
  const path = join(rig.root, "test file.cmd");
  await Bun.write(path, "@echo batch %1\r\n");
  expect(await exec(path, "a")).toEqual({ code: 255, out: "", err: "error: A batch file needs a shell. Use the shell cmd.\n" });
  expect((await shell('"' + path + '" a', "--shell", "cmd")).out).toBe("batch a\r\n");
});

// Working folder, environment, input

test("the working folder can be set, and the default is the home folder", async () => {
  const command = windows ? "(Get-Location).Path" : "pwd -P";
  const folder = join(rig.root, "work \u65e5");
  mkdirSync(folder);
  expect((await shell(command)).out.trim()).toBe(realpathSync.native(homedir()));
  expect((await shell(command, "--cwd", folder)).out.trim()).toBe(realpathSync.native(folder));
  const missing = await shell(command, "--cwd", join(folder, "missing"));
  expect(missing.code).toBe(255);
  expect(missing.err).toMatch(/^error: The working folder cannot be used: It was not found/);
});

test("environment variables can be set", async () => {
  const command = windows ? '"$env:ALR_A|$env:ALR_B|$($env:PATH.Length -gt 0)"' : 'echo "$ALR_A|$ALR_B|${PATH:+True}"';
  const result = await shell(command, "--env", "ALR_A=old", "--env", "ALR_A=x=\u00e4 y", "--env", "ALR_B=2");
  expect(result.out.trim()).toBe("x=\u00e4 y|2|True");
  const name = windows ? "Path" : "PATH";
  const path = windows ? "$env:PATH" : 'echo "$PATH"';
  expect((await shell(path, "--shell", windows ? "powershell" : "/bin/sh", "--env", name + "=only")).out.trim()).toBe("only");
});

test("standard input reaches the command with no change", async () => {
  const data = new Uint8Array(5_000_000).map((_, i) => (i * 31 + (i >> 8)) & 0xff);
  const result = await rig.alrInput(data, "run", rig.address, "--stdin", "--exec", ...helper, "copy");
  expect(result).toEqual({ code: 0, out: data.length + " " + createHash("sha256").update(data).digest("hex") + "\n", err: "" });
});

test("without --stdin the input is empty", async () => {
  const child = rig.open("run", rig.address, "--exec", ...helper, "copy");
  expect((await new Response(child.stdout).text()).startsWith("0 ")).toBe(true);
  expect(await child.exited).toBe(0);
});

test("alr ends with the command, also if its input stays open", async () => {
  const child = rig.open("run", rig.address, "--stdin", "exit 4");
  expect(await child.exited).toBe(4);
});

test("a command can ignore a large input", async () => {
  expect((await rig.alrInput(new Uint8Array(3_000_000), "run", rig.address, "--stdin", "exit 6")).code).toBe(6);
});

// Many commands, and their end

test("16 commands run at the same time, and one more gets a clear error", async () => {
  const children = Array.from({ length: 16 }, () => rig.open("run", rig.address, "--stdin", "--exec", ...helper, "tree", "0"));
  await Promise.all(children.map((child) => readUntil(child.stdout.getReader(), (text) => text.includes("\n"))));
  expect(await shell("exit 0")).toEqual({
    code: 255, out: "", err: "error: 16 commands of this Controller run on the Target. Wait until one ends.\n",
  });
  children[0]!.kill();
  await children[0]!.exited;
  let code: number | null = 255;
  for (let tries = 0; tries < 20 && code !== 0; tries++) code = (await shell("exit 0")).code;
  expect(code).toBe(0);
  for (const child of children) child.kill();
  await Promise.all(children.map((child) => child.exited));
});

async function startTree(address: string) {
  const child = rig.open("run", address, "--exec", ...helper, "tree", "2");
  const text = await readUntil(child.stdout.getReader(), (all) => all.split("\n").length > 3);
  const pids = text.trim().split("\n").map(Number);
  expect(pids.length).toBe(3);
  expect(pids.every(runs)).toBe(true);
  return { child, pids };
}

test("a lost connection stops the command and its child processes", async () => {
  gate = new Gate(rig.port);
  const { child, pids } = await startTree(gate.address);
  gate.block();
  const error = await new Response(child.stderr).text();
  expect(await child.exited).toBe(255);
  expect(error).toBe("error: " + gate.address + ": The other side does not answer.\n");
  await until(() => !pids.some(runs), 20_000);
}, 60_000);

test("the end of alr stops the command and its child processes", async () => {
  const { child, pids } = await startTree(rig.address);
  child.kill();
  await child.exited;
  await until(() => !pids.some(runs));
});

test("the end of the Target Tool stops the command", async () => {
  const { child, pids } = await startTree(rig.address);
  await rig.stopTarget();
  expect(await child.exited).toBe(255);
  // Linux stops only the first process then. Each other one is stopped by its service.
  await until(() => !(windows ? pids : pids.slice(0, 1)).some(runs));
  for (const pid of pids) if (runs(pid)) process.kill(pid, "SIGKILL");
});

test("alr does not wait for a program in the background, and that program continues", async () => {
  const marker = join(rig.root, "marker");
  const code = "await Bun.sleep(12000); await Bun.write(process.argv.at(-1), 'x')";
  const start = Date.now();
  const result = windows
    ? await exec(process.execPath, "-e",
        "Bun.spawn([process.execPath, '-e', " + JSON.stringify(code) + ", " + JSON.stringify(marker) +
        "], { stdin: 'ignore', stdout: 'inherit', stderr: 'inherit', detached: true }).unref(); console.log('started')")
    : await shell("'" + process.execPath + "' -e \"" + code + "\" '" + marker + "' & echo started");
  expect(result).toEqual({ code: 0, out: "started\n", err: "" });
  expect(Date.now() - start).toBeLessThan(11_000);
  expect(existsSync(marker)).toBe(false);
  await until(() => existsSync(marker), 30_000);
});

// The PATH of a service can have a folder of another account.
test.if(!windows && process.getuid!() !== 0)("a folder in PATH that cannot be read does not hide that a program is missing", async () => {
  const [locked, programs] = [join(rig.root, "locked"), join(rig.root, "programs")];
  mkdirSync(locked);
  mkdirSync(programs);
  symlinkSync(realpathSync("/bin/sh"), join(programs, "sh"));
  writeFileSync(join(programs, "not-a-program"), "");
  const path = `PATH=${locked}:${programs}`;
  const run = (...args: string[]) => rig.alr("run", rig.address, "--env", path, ...args);
  chmodSync(locked, 0);
  try {
    expect((await run("--exec", "missing-program")).err).toContain("The program cannot be used: It was not found");
    expect((await run("--exec", "not-a-program")).err).toContain("The program cannot be used: The permission is missing");
    // No bash is in this PATH, so sh runs the command.
    expect(await run("echo works")).toEqual({ code: 0, out: "works\n", err: "" });
  } finally {
    chmodSync(locked, 0o700);
  }
});

test.if(windows)("a program in the working folder has no priority over a program in PATH", async () => {
  // Some tools set this variable for all their processes. It would hide the defect.
  const name = "NoDefaultCurrentDirectoryInExePath";
  const old = process.env[name];
  delete process.env[name];
  try {
    await rig.stopTarget();
    await rig.startTarget();
    const folder = join(rig.root, "work");
    mkdirSync(folder);
    copyFileSync(join(process.env.SystemRoot!, "System32", "hostname.exe"), join(folder, "whoami.exe"));
    copyFileSync(join(process.env.SystemRoot!, "System32", "hostname.exe"), join(folder, "alr-only-here.exe"));
    const inFolder = (...args: string[]) => rig.alr("run", rig.address, "--cwd", folder, "--exec", ...args);
    // Windows looks in its own folder before PATH.
    const good = Bun.spawnSync([join(process.env.SystemRoot!, "System32", "whoami.exe")]).stdout.toString();
    expect((await inFolder("whoami")).out).toBe(good);
    expect((await inFolder("whoami.exe")).out).toBe(good);
    expect((await inFolder("alr-only-here")).err).toContain("It was not found");
    // A path still starts at the working folder, and the command does not get the variable.
    expect((await inFolder(".\\alr-only-here.exe")).code).toBe(0);
    expect((await inFolder("cmd", "/d", "/c", "set", name)).code).toBe(1);
  } finally {
    if (old !== undefined) process.env[name] = old;
  }
});

// Wrong use

test("wrong arguments print the usage", async () => {
  for (const args of [[], [rig.address], [rig.address, "a", "b"], [rig.address, "--exec"], [rig.address, "--wrong", "x"],
    [rig.address, "--env", "=x", "a"], [rig.address, "--shell", "sh", "--exec", "a"]]) {
    const result = await rig.alr("run", ...args);
    expect(result.code).toBe(255);
    expect(result.err).toStartWith("usage: alr run <target>");
  }
});

test("a command that is too long gives a clear error", async () => {
  expect(await shell("#" + "x".repeat(20_000))).toEqual({
    code: 255, out: "", err: "error: The command is too long. Send a long script with --stdin.\n",
  });
});

test("the Target Tool refuses fields that are wrong", async () => {
  await rig.alr("ping", rig.address);
  const field = (tag: number, text: string, size = text.length) => [tag, size >> 8, size & 0xff, ...new TextEncoder().encode(text)];
  const wrong = [
    [], [1], [1, 0], field(1, "echo", 5), field(1, "echo", 0xffff), field(99, "x"), [...field(1, "echo"), ...field(99, "x")],
    field(1, "a\0b"), [...field(1, "echo"), ...field(1, "echo")], [...field(1, "echo"), ...field(2, "echo")],
    [...field(2, "echo"), ...field(3, "sh")], field(3, "sh"), [...field(1, "echo"), ...field(5, "NAME")],
    [...field(1, "echo"), ...field(5, "=x")], [...field(1, "echo"), ...field(4, "")],
    Array.from({ length: 300 }, () => field(2, "x")).flat(),
  ];
  const client = await Client.connect(rig.endpoint);
  client.send(hello());
  for (const [index, bytes] of wrong.entries()) {
    client.send(open(index + 1, 10, rig.address, new Uint8Array(bytes)));
    const answer = await client.next((packet) => packet.type === Type.result);
    expect(result(answer!)).toEqual({ status: 2, code: 0, text: "The arguments of the request are wrong." });
  }
  client.close();
  expect((await shell("exit 3")).code).toBe(3);
});
