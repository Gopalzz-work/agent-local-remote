// Commands as the person who did the setup. The Target Tool runs as this user here, so no root is necessary.
// install_linux.test.ts proves the change from root to the user, and the login files.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { existsSync, readdirSync, readFileSync, realpathSync } from "node:fs";
import { userInfo } from "node:os";
import { join } from "node:path";
import { Rig } from "./rig";

const linux = process.platform === "linux";
const user = userInfo();
const helper = [process.execPath, join(import.meta.dir, "fixtures", "program.ts")];
const base = { code: 0, err: "" };

let rig: Rig;
beforeEach(async () => {
  if (!linux) return;
  rig = await Rig.start();
  await rig.stopTarget();
  Object.assign(rig.targetEnv, { ALR_ACCOUNT: user.username, HOME: "/wrong", USER: "wrong" });
  await rig.startTarget();
});
afterEach(async () => {
  if (linux) await rig.stop();
});

const alr = (...args: string[]) => rig.alr("run", rig.address, ...args);

test.if(linux)("a command has the home folder and the name of the user, and no variable of alr", async () => {
  const result = await alr('echo "$HOME|$USER|$LOGNAME|$(pwd)|$ALR_ACCOUNT"');
  expect(result).toEqual({ ...base, out: `${user.homedir}|${user.username}|${user.username}|${realpathSync(user.homedir)}|\n` });
});

test.if(linux)("a program gets each argument with no change", async () => {
  const args = ["", "two words", "$HOME", "'\"\\", "line\nline", "*", "--"];
  const result = await alr("--exec", ...helper, "arguments", ...args);
  expect(JSON.parse(result.out)).toEqual(args);
});

test.if(linux)("the options of a command come after the login files", async () => {
  const result = await alr("--env", "PATH=/usr/bin:/bin:/last", "--env", "OWN=a b", "--cwd", "/tmp", 'echo "$PATH|$OWN|$(pwd)"');
  expect(result).toEqual({ ...base, out: `/usr/bin:/bin:/last|a b|${realpathSync("/tmp")}\n` });
});

// The library makes the start of a program slow, as a login file can do.
const slowStart = join(process.env.ALR_BIN!, "slow_start.so");
test.if(existsSync(slowStart))("the arguments of no process have the value of a variable", async () => {
  await rig.stopTarget();
  rig.targetEnv.LD_PRELOAD = realpathSync(slowStart);
  await rig.startTarget();
  const command = rig.open("run", rig.address, "--env", "TOKEN=alr-secret", "--exec", "printenv", "TOKEN");
  // The leak check of a sanitizer build copies the client at its end. The copy has the arguments of the client.
  let client = "";
  const seen: string[] = [];
  let starts = 0;
  while (command.exitCode === null) {
    for (const id of readdirSync("/proc").filter((name) => /^\d+$/.test(name))) {
      let text = "";
      try { text = readFileSync("/proc/" + id + "/cmdline", "utf8").replaceAll("\0", " "); } catch { continue; }
      if (Number(id) === command.pid) {
        client ||= text.includes("alr-secret") ? text : "";
        continue;
      }
      if (text.includes(" launch ") && text.includes("printenv")) starts++;
      if (text.includes("alr-secret")) seen.push(text);
    }
    await Bun.sleep(5);
  }
  expect(await new Response(command.stdout).text()).toBe("alr-secret\n");
  expect(starts).toBeGreaterThan(0);
  expect(client).toContain("TOKEN=alr-secret");
  expect(seen.filter((text) => text !== client)).toEqual([]);
});

test.if(linux)("the standard input goes to the command and not to a login file", async () => {
  expect(await rig.alrInput("one\ntwo\n", "run", rig.address, "--stdin", "cat")).toEqual({ ...base, out: "one\ntwo\n" });
});

test.if(linux)("the exit code, a signal and standard error arrive", async () => {
  expect(await alr("echo wrong >&2; exit 7")).toEqual({ code: 7, out: "", err: "wrong\n" });
  expect((await alr("kill -TERM $$")).code).toBe(143);
});

test.if(linux)("a program or a folder that does not exist is an error of alr", async () => {
  const program = await alr("--exec", "/missing/program");
  expect(program.code).toBe(255);
  expect(program.err).toMatch(/^error: .*The program cannot be used: It was not found .*\/missing\/program\n$/);
  const folder = await alr("--cwd", "/missing", "true");
  expect(folder.code).toBe(255);
  expect(folder.err).toContain("The working folder cannot be used: It was not found");
});

test.if(linux)("a cancelled command stops with its child processes", async () => {
  const live = rig.open("run", rig.address, "--exec", ...helper, "tree", "2");
  const reader = live.stdout.getReader();
  let text = "";
  while (text.split("\n").length < 4) text += new TextDecoder().decode((await reader.read()).value);
  live.kill("SIGKILL");
  const pids = text.match(/\d+/g)!.map(Number);
  const runs = (pid: number) => { try { return process.kill(pid, 0); } catch { return false; } };
  for (let i = 0; i < 200 && pids.some(runs); i++) await Bun.sleep(50);
  expect(pids.filter(runs)).toEqual([]);
});

test.if(linux)("an operation on files that does not stop after a cancel does not block the next ones for a long time", async () => {
  const read = () => rig.alr("read", rig.address, import.meta.path, "--lines", "1");
  expect((await read()).code).toBe(0);
  // It has the same effect as a network drive that does not answer.
  process.kill((await rig.filesProcess())!, "SIGSTOP");
  const stuck = rig.start("read", rig.address, import.meta.path);
  await Bun.sleep(500);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  stuck.kill("SIGKILL");
  const other = rig.open("read", rig.address, import.meta.path);
  expect(await new Response(other.stderr).text()).toContain("Another operation on files did not stop");
  expect(await other.exited).toBe(255);
  expect((await read()).code).toBe(0);
}, 60_000);

test.if(linux)("a process for the files that does not end by itself is stopped", async () => {
  const read = () => rig.alr("read", rig.address, import.meta.path, "--lines", "1");
  expect((await read()).code).toBe(0);
  // A program of the person can do this. Each such process would keep one of the places for processes.
  const stuck = (await rig.filesProcess())!;
  process.kill(stuck, "SIGSTOP");
  const runs = () => existsSync("/proc/" + stuck);
  // It is not necessary after 30 s without work, and it then has 5 s for its end.
  await Bun.sleep(28_000);
  expect(runs()).toBeTrue();
  for (let i = 0; i < 150 && runs(); i++) await Bun.sleep(100);
  expect(runs()).toBeFalse();
  expect((await read()).code).toBe(0);
  expect(await rig.filesProcess()).not.toBe(stuck);
}, 60_000);

test.if(linux && user.uid !== 0)("root is refused if the Target Tool does not run as root", async () => {
  const result = await alr("--root", "id -u");
  expect(result.code).toBe(255);
  expect(result.err).toContain("The Target Tool does not run as root");
  const json = await rig.alr("--json", "run", rig.address, "--root", "id -u");
  expect(JSON.parse(json.out)).toMatchObject({ exitCode: 255, stdout: "", error: expect.stringContaining("does not run as root") });
});

test.if(linux && user.uid !== 0)("an operation on files as root is refused if the Target Tool does not run as root", async () => {
  const result = await rig.alr("read", rig.address, "/etc/hostname", "--root");
  expect(result).toMatchObject({ code: 255, out: "", err: expect.stringContaining("The Target Tool does not run as root") });
});

test.if(linux && user.uid !== 0)("another user is refused if the Target Tool does not run as root", async () => {
  await rig.stopTarget();
  rig.targetEnv.ALR_ACCOUNT = "root";
  await rig.startTarget();
  expect((await alr("id -u")).err).toContain("it cannot use another user account");
  expect((await rig.alr("read", rig.address, "/etc/hostname")).err).toContain("it cannot use another user account");
});

test.if(process.platform === "win32")("root is refused on Windows", async () => {
  rig = await Rig.start();
  try {
    const result = await alr("--root", "exit 0");
    expect(result.code).toBe(255);
    expect(result.err).toContain("Windows has no root");
    const file = await rig.alr("list", rig.address, import.meta.dir, "--root");
    expect(file).toMatchObject({ code: 255, err: expect.stringContaining("Windows has no root") });
  } finally {
    await rig.stop();
  }
});
