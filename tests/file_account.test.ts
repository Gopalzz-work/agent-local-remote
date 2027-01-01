// On Linux, the Target Tool runs as root here, and the person is this user. Each file operation must have only the rights of the
// person. It needs sudo with no password, so it runs only with ALR_SUDO_TESTS=1, on a CI runner or in a container.
// install_windows.test.ts has the same test for Windows.
import { afterAll, beforeAll, beforeEach, expect, test } from "bun:test";
import { chmodSync, existsSync, mkdirSync, readdirSync, readFileSync, readlinkSync, renameSync, rmSync, statSync, symlinkSync, writeFileSync } from "node:fs";
import { userInfo } from "node:os";
import { join } from "node:path";
import { Rig } from "./rig";

const active = process.platform === "linux" && process.env.ALR_SUDO_TESTS === "1" && process.getuid!() !== 0;
const only = test.if(active);
const user = userInfo();
const GROUP = "alr-file-group";

let rig: Rig;
let count = 0;
/** A folder of root with files that the person can neither read nor change. */
let closed = "";
/** A folder of the person. */
let own = "";
/** A folder on "this PC" for push and pull. */
let here = "";

async function sudo(...args: string[]) {
  const child = Bun.spawn(["sudo", "-n", ...args], { stdin: "ignore", stdout: "pipe", stderr: "pipe" });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  if (code !== 0) throw new Error(args.join(" ") + ": " + code + " " + out + err);
  return out;
}

beforeAll(async () => {
  if (!active) return;
  rig = await Rig.start();
  await rig.stopTarget();
  chmodSync(rig.root, 0o755);
  rig.targetPrefix = ["sudo", "-n", "env", "ALR_ACCOUNT=" + user.username];
  await rig.startTarget();
});
afterAll(async () => {
  if (!active) return;
  await rig.alr("stop");
  await rig.stopTarget();
  await sudo("rm", "-r", ...readdirSync(rig.root).filter((name) => name !== "controller").map((name) => join(rig.root, name)));
  await rig.stop();
});
beforeEach(async () => {
  if (!active) return;
  count++;
  closed = join(rig.root, "closed" + count);
  own = join(rig.root, "own" + count);
  here = join(rig.root, "here" + count);
  for (const folder of [own, here]) mkdirSync(folder);
  await sudo("mkdir", "-p", join(closed, "folder"));
  await sudo("sh", "-c", 'echo secret > "$1/file"; echo secret > "$1/folder/inner"; chmod 700 "$1/folder"; chmod 600 "$1/file"', "sh", closed);
  // The person makes these links. It needs no right on the other side.
  symlinkSync(closed, join(own, "out"));
  symlinkSync(join(closed, "file"), join(own, "link"));
  symlinkSync(join(closed, "folder"), join(own, "folder"));
  writeFileSync(join(own, "mine"), "mine\n");
  writeFileSync(join(here, "mine"), "mine\n");
});

/** Everything in the folder of root: names, owners, permissions and content. */
async function state() {
  const text = await sudo("sh", "-c", 'cd "$1" && find . -exec stat -c "%n %U:%G %a" {} + | sort && find . -type f | sort | xargs cat', "sh", closed);
  expect(text).toContain("./file root:root 600");
  return text;
}

/** Each operation with a path that goes through a link of the person. */
const operations: [name: string, args: () => string[], input?: string][] = [
  ["read", () => ["read", rig.address, join(own, "link")]],
  ["read through a folder", () => ["read", rig.address, join(own, "out/file")]],
  ["write", () => ["write", rig.address, join(own, "link")], "bad\n"],
  ["write a new file", () => ["write", rig.address, join(own, "out/new")], "bad\n"],
  ["write with a new folder", () => ["write", rig.address, join(own, "out/a/b")], "bad\n"],
  ["edit", () => ["edit", rig.address, join(own, "link"), "--version", "0000000000000000", "--old", "secret", "--new", "bad"]],
  ["list", () => ["list", rig.address, join(own, "folder")]],
  ["find", () => ["find", rig.address, join(own, "folder"), "*"]],
  ["search", () => ["search", rig.address, join(own, "link"), "secret"]],
  ["move into it", () => ["move", rig.address, join(own, "mine"), join(own, "out/moved")]],
  ["move out of it", () => ["move", rig.address, join(own, "out/file"), join(own, "moved")]],
  ["move over a file", () => ["move", rig.address, join(own, "mine"), join(own, "out/file"), "--replace"]],
  ["delete", () => ["delete", rig.address, join(own, "out/file")]],
  ["delete a folder", () => ["delete", rig.address, join(own, "out/folder"), "--folder"]],
  ["push a file", () => ["push", rig.address, join(here, "mine"), join(own, "link")]],
  ["push a new file", () => ["push", rig.address, join(here, "mine"), join(own, "out/pushed")]],
  ["push a folder", () => ["push", rig.address, here, join(own, "out/pushed")]],
  ["pull a file", () => ["pull", rig.address, join(own, "link"), join(here, "pulled")]],
  ["pull a folder", () => ["pull", rig.address, join(own, "folder"), join(here, "pulled")]],
];

for (const [name, args, input] of operations) {
  only(name + ": a link of the person gives no right of root", async () => {
    const before = await state();
    const result = await rig.alrInput(input ?? "", ...args());
    expect(result.code).toBe(255);
    expect(result.out + result.err).not.toContain("secret\n");
    expect(result.err).toContain("does not permit this access");
    expect(await state()).toBe(before);
    expect(readdirSync(own).sort()).toEqual(["folder", "link", "mine", "out"]);
    expect(existsSync(join(here, "pulled"))).toBeFalse();
  });
}

only("each function of a Script has only the rights of the person", async () => {
  const before = await state();
  const script = `
    const own = ${JSON.stringify(own)}, here = ${JSON.stringify(here)};
    const other = target(${JSON.stringify(rig.address)});
    const calls = {
      read: () => read(own + "/link"), write: () => write(own + "/out/new", "bad"),
      edit: () => edit(own + "/link", "secret", "bad", { version: "0000000000000000" }),
      glob: () => glob("**/*", { cwd: own + "/folder" }), grep: () => grep("secret", { path: own + "/folder" }),
      list: () => list(own + "/folder"), move: () => move(own + "/mine", own + "/out/moved"), rm: () => rm(own + "/out/file"),
      push: () => push(here + "/mine", own + "/out/new"), pull: () => pull(own + "/link", here + "/pulled"),
      from: () => copyTo(own + "/link", other, own + "/copied"), to: () => copyTo(own + "/mine", other, own + "/out/copied"),
    };
    for (const [name, call] of Object.entries(calls)) {
      console.log(name, await call().then((value) => "worked: " + JSON.stringify(value), (error) => /does not permit this access/.test(error.message) ? "refused" : String(error)));
    }`;
  const result = await rig.alrInput(script, "script", rig.address);
  const names = ["read", "write", "edit", "glob", "grep", "list", "move", "rm", "push", "pull", "from", "to"];
  expect(result).toMatchObject({ code: 0, out: names.map((name) => name + " refused\n").join("") });
  expect(await state()).toBe(before);
});

only("the option --root gives each operation the rights of root", async () => {
  const good = async (input: string, ...args: string[]) => {
    const result = await rig.alrInput(input, ...args);
    expect({ args, code: result.code, err: result.code === 0 ? "" : result.err }).toEqual({ args, code: 0, err: "" });
    return result;
  };
  const a = rig.address;
  const file = join(own, "link");
  const read = await good("", "read", a, file, "--root");
  expect(read.out).toBe("secret\n");
  const version = /^version (\w+),/.exec(read.err)![1]!;
  await good("", "edit", a, file, "--version", version, "--old", "secret", "--new", "changed", "--root");
  expect((await good("", "search", a, closed, "changed", "--root")).out).toBe("file:1:changed\n");
  await good("new\n", "write", a, join(closed, "new"), "--root");
  expect(await sudo("stat", "-c", "%U %a", join(closed, "new"))).toBe("root 644\n");
  expect((await good("", "list", a, join(closed, "folder"), "--root")).out).toContain("\tinner\n");
  expect((await good("", "find", a, closed, "inner", "--root")).out).toBe("folder/inner\n");
  await good("", "move", a, join(closed, "new"), join(closed, "file"), "--replace", "--root");
  await good("", "push", a, join(here, "mine"), join(closed, "pushed"), "--root");
  await good("", "pull", a, join(closed, "folder"), join(here, "pulled"), "--root");
  expect(readFileSync(join(here, "pulled/inner"), "utf8")).toBe("secret\n");
  await good("", "delete", a, join(closed, "folder"), "--folder", "--root");
  expect(await sudo("ls", closed)).toBe("file\npushed\n");
});

only("a Script can ask for root", async () => {
  const script = `
    const root = { root: true }, closed = ${JSON.stringify(closed)}, here = ${JSON.stringify(here)};
    await write(closed + "/new", "one\\ntwo\\n", root);
    await edit(closed + "/new", "two", "three", root);
    console.log(await read(closed + "/new", root));
    console.log((await list(closed + "/folder", root)).length, await glob("*", { cwd: closed + "/folder", ...root }));
    console.log((await grep("thr.e", { path: closed, ...root })).map((one) => one.line));
    await move(closed + "/new", closed + "/moved", root);
    await push(here + "/mine", closed + "/pushed", root);
    await pull(closed + "/folder", here + "/pulled", root);
    const other = target(${JSON.stringify(rig.address)});
    await copyTo(closed + "/folder", other, closed + "/copied", { root: true, otherRoot: true });
    console.log(await copyTo(closed + "/folder", other, closed + "/refused", root).catch((error) => error.message));
    console.log(await rm(closed + "/folder", { recursive: true, ...root }));`;
  const result = await rig.alrInput(script, "script", rig.address);
  expect(result).toMatchObject({ code: 0, err: "" });
  expect(result.out).toMatch(/^one\nthree\n\n1 \[ "inner" \]\n\[ 2 \]\n.*does not permit this access.*\n2\n$/);
  expect(await sudo("ls", closed)).toBe("copied\nfile\nmoved\npushed\n");
});

only("new files and folders belong to the person", async () => {
  expect((await rig.alrInput("x", "write", rig.address, join(own, "a/b/new"))).code).toBe(0);
  expect((await rig.alr("push", rig.address, here, join(own, "pushed"))).code).toBe(0);
  for (const name of ["a", "a/b", "a/b/new", "pushed", "pushed/mine"]) {
    const { uid, gid } = statSync(join(own, name));
    expect({ name, uid, gid }).toEqual({ name, uid: user.uid, gid: user.gid });
  }
});

only("the process for the files has the identity and the groups of the person, and no capability", async () => {
  await rig.alr("read", rig.address, join(own, "mine"));
  const all = (await sudo("sh", "-c", 'for i in /proc/[0-9]*; do echo "$i $(tr "\\0" " " < $i/cmdline)"; done 2>/dev/null')).split("\n")
    .filter((line) => line.endsWith(" alr-target files ")).map((line) => /\d+/.exec(line)![0]);
  const mine: string[] = [];
  for (const id of all) {
    const status = await sudo("cat", "/proc/" + id + "/status");
    if (!status.includes("Uid:\t" + user.uid + "\t")) continue;
    mine.push(id);
    const field = (name: string) => new RegExp("^" + name + ":\\s*(.*)$", "m").exec(status)![1]!.trim();
    expect(field("Uid").split("\t")).toEqual(Array(4).fill(String(user.uid)));
    expect(field("Gid").split("\t")).toEqual(Array(4).fill(String(user.gid)));
    const groups = (await sudo("id", "-G", user.username)).trim().split(" ").map(Number).sort((a, b) => a - b);
    expect(field("Groups").split(" ").map(Number).sort((a, b) => a - b)).toEqual(groups);
    for (const name of ["CapPrm", "CapEff", "CapAmb"]) expect(field(name)).toBe("0000000000000000");
    // Only its three streams. It has no socket and no state file of the Target Tool.
    const files = readdirSync("/proc/" + id + "/fd").map((name) => readlinkSync("/proc/" + id + "/fd/" + name));
    expect(files.filter((name) => !name.startsWith("pipe:"))).toEqual([]);
  }
  expect(mine).toHaveLength(1);
});

only("a link that changes during the operations never leads root out of the folder", async () => {
  const before = await state();
  mkdirSync(join(own, "real"));
  symlinkSync(join(own, "real"), join(own, "way"));
  let changes = 0;
  let ended = false;
  // The new link replaces the old one in one step, so the path always exists.
  const change = (async () => {
    while (!ended) {
      const next = join(own, "next");
      symlinkSync(changes % 2 === 0 ? closed : join(own, "real"), next);
      renameSync(next, join(own, "way"));
      changes++;
      await Bun.sleep(0);
    }
  })();
  let good = 0;
  let refused = 0;
  for (let i = 0; i < 40; i++) {
    const results = await Promise.all([
      rig.alrInput("bad " + i, "write", rig.address, join(own, "way/new" + i)),
      rig.alr("push", rig.address, here, join(own, "way/pushed" + i)),
      rig.alr("delete", rig.address, join(own, "way/file")),
      rig.alr("read", rig.address, join(own, "way/file")),
    ]);
    good += results.slice(0, 2).filter((one) => one.code === 0).length;
    refused += results.slice(0, 2).filter((one) => one.code === 255).length;
    expect(results[3]!.out).not.toContain("secret");
  }
  ended = true;
  await change;
  expect(changes).toBeGreaterThan(40);
  // Both sides of the race occurred.
  expect(good).toBeGreaterThan(0);
  expect(refused).toBeGreaterThan(0);
  expect(await state()).toBe(before);
}, 120_000);

only("an account that does not exist gives the same error as a command, and never uses root", async () => {
  await rig.stopTarget();
  const prefix = rig.targetPrefix;
  rig.targetPrefix = ["sudo", "-n", "env", "ALR_ACCOUNT=alr-no-such-user"];
  await rig.startTarget();
  try {
    const command = await rig.alr("run", rig.address, "true");
    const file = await rig.alr("read", rig.address, join(closed, "file"));
    expect(file).toEqual({ code: 255, out: "", err: command.err });
    expect(file.err).toContain("does not exist on the Target");
  } finally {
    await rig.stopTarget();
    rig.targetPrefix = prefix;
    await rig.startTarget();
  }
});

/** Runs a script in Windows PowerShell and returns its output. */
async function powershell(script: string) {
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-EncodedCommand", Buffer.from("$ProgressPreference = 'SilentlyContinue'; $ErrorActionPreference = 'Stop'; " + script, "utf16le").toString("base64")], {
    // PowerShell 7 sets this path, and Windows PowerShell cannot load its modules with it.
    env: { ...process.env, PSModulePath: undefined }, stdin: "ignore", stdout: "pipe", stderr: "pipe",
  });
  const [out, err, code] = await Promise.all([new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited]);
  expect({ code, err }).toEqual({ code: 0, err: "" });
  return out.trim().replaceAll("\r\n", "\n");
}

const other = process.env.ALR_OTHER_USER;
/** Runs a script as the second account, which has no administrator rights. */
async function asOther(folder: string, script: string) {
  const path = join(folder, "script.ps1");
  // Without this mark, Windows PowerShell reads the letters that are not ASCII incorrectly.
  writeFileSync(path, "\ufeff$ErrorActionPreference = 'Stop'; " + script);
  await powershell(`$password = ConvertTo-SecureString $env:ALR_OTHER_PASSWORD -AsPlainText -Force
    $account = New-Object Management.Automation.PSCredential '${other}', $password
    $process = Start-Process powershell.exe -Credential $account -WorkingDirectory C:\\ -PassThru -Wait \`
      -ArgumentList '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', '"${path}"'
    if ($process.ExitCode -ne 0) { throw "exit code $($process.ExitCode)" }`);
}

// The Target Tool must have administrator rights here, and the second account must not. So only CI runs it.
// "junction": each account can make one. "link": Windows permits it to each account only in the developer mode.
for (const kind of ["junction", "link"]) {
  test.if(process.platform === "win32" && other !== undefined)(`a ${kind} of a program without administrator rights does not lead an administrator`, async () => {
    const windows = await Rig.start();
    const shared = join(process.env.PUBLIC!, `alr-${crypto.randomUUID()}`);
    const mode = "HKLM:\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock";
    let old = "";
    try {
      const secret = join(windows.root, "closed");
      const local = join(windows.root, "here");
      mkdirSync(join(secret, "inner"), { recursive: true });
      mkdirSync(shared);
      mkdirSync(local);
      for (const file of ["file", "inner/file"]) writeFileSync(join(secret, file), "secret\n");
      writeFileSync(join(local, "mine"), "mine\n");
      writeFileSync(join(shared, "mine"), "mine\n");
      // Each account can change this folder, as a folder that is made in C:\.
      expect(await powershell(`$rights = [IO.Directory]::GetAccessControl('${shared}')
        $rights.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule([Security.Principal.SecurityIdentifier]'S-1-5-11', 'Modify', 'ContainerInherit, ObjectInherit', 'None', 'Allow')))
        [IO.Directory]::SetAccessControl('${shared}', $rights)
        ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)`)).toBe("True");
      if (kind === "link") {
        old = await powershell(`(Get-ItemProperty '${mode}' -ErrorAction SilentlyContinue).AllowDevelopmentWithoutDevLicense
          New-Item -Force '${mode}' | Out-Null; Set-ItemProperty '${mode}' AllowDevelopmentWithoutDevLicense 1 -Type DWord`);
      }
      const make = (name: string) => `cmd /c mklink ${kind === "link" ? "/D" : "/J"} "${shared}\\${name}" "${secret}"; if ($LASTEXITCODE -ne 0) { exit 1 }`;
      await asOther(shared, make("out"));
      await powershell(make("good"));
      const state = () => readdirSync(secret, { recursive: true }).map(String).sort().join() + readFileSync(join(secret, "file")) + readFileSync(join(secret, "inner/file"));
      const before = state();

      // Without the protection, the same path works: a command has the same account and the same rights.
      const a = windows.address;
      expect(await windows.alr("run", a, `Get-Content '${shared}\\out\\file'`)).toMatchObject({ code: 0, out: "secret\r\n" });
      // A link of an administrator works.
      expect(await windows.alr("read", a, join(shared, "good/file"))).toMatchObject({ code: 0, out: "secret\n" });

      const out = (name: string) => join(shared, "out", name);
      for (const args of [
        ["read", a, out("file")], ["write", a, out("file")], ["write", a, out("new")], ["write", a, out("a\\b")],
        ["edit", a, out("file"), "--version", "0000000000000000", "--old", "secret", "--new", "bad"],
        ["list", a, join(shared, "out")], ["list", a, out("inner")], ["find", a, join(shared, "out"), "*"], ["search", a, out("file"), "secret"],
        ["move", a, join(shared, "mine"), out("moved")], ["move", a, out("file"), join(shared, "moved")],
        ["delete", a, out("file")], ["delete", a, out("inner"), "--folder"],
        ["push", a, join(local, "mine"), out("new")], ["push", a, local, out("new")], ["push", a, local, join(shared, "out")],
        ["pull", a, out("file"), join(local, "pulled")], ["pull", a, out("inner"), join(local, "pulled")],
      ]) {
        const { code, err } = await windows.alr(...args);
        expect({ args, code, err }).toEqual({ args, code: 255, err: expect.stringMatching(/a program without administrator rights made.*use alr run/) });
      }
      expect(state()).toBe(before);
      expect(readdirSync(shared).sort()).toEqual(["good", "mine", "out", "script.ps1"]);

      // Inside a folder it is a link as each other one: a list shows it, and nothing follows it.
      expect((await windows.alr("list", a, shared)).out).toMatch(/link.*\tout\r?\n/);
      expect((await windows.alr("find", a, shared, "file")).out).toBe("");
      expect((await windows.alr("search", a, shared, "secret")).out).toBe("");
      expect((await windows.alr("pull", a, shared, join(local, "copy"))).code).toBe(0);
      expect(readdirSync(join(local, "copy")).sort()).toEqual(["mine", "script.ps1"]);
      expect((await windows.alr("delete", a, shared, "--folder")).code).toBe(0);
      expect(existsSync(shared)).toBeFalse();
      expect(state()).toBe(before);
    } finally {
      if (kind === "link") await powershell(old ? `Set-ItemProperty '${mode}' AllowDevelopmentWithoutDevLicense ${old}` : `Remove-ItemProperty '${mode}' AllowDevelopmentWithoutDevLicense -ErrorAction SilentlyContinue`);
      rmSync(shared, { recursive: true, force: true });
      await windows.stop();
    }
  });
}

test.if(process.platform === "win32")("the Windows process for the files has no privilege that passes access rights, and its files have the correct owner", async () => {
  const windows = await Rig.start();
  try {
    const path = join(windows.root, "new");
    const old = join(windows.root, "old");
    await powershell(`Set-Content '${old}' 'old'; $rights = [IO.File]::GetAccessControl('${old}')
      $rights.SetOwner([Security.Principal.WindowsIdentity]::GetCurrent().User); [IO.File]::SetAccessControl('${old}', $rights)`);
    for (const file of [path, old]) {
      expect(await windows.alrInput("x", "write", windows.address, file)).toMatchObject({ code: 0, err: "" });
    }
    // 23 is SeChangeNotifyPrivilege. An administrator is not the owner of a new file, because each program of the person could
    // then change it without administrator rights. An old file keeps its owner.
    const script = `
      Add-Type -Namespace Alr -Name Native -MemberDefinition @'
        [DllImport("advapi32.dll", SetLastError = true)] public static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
        [DllImport("advapi32.dll", SetLastError = true)] public static extern bool GetTokenInformation(IntPtr token, int kind, byte[] data, int size, out int used);
'@
      $id = (Get-CimInstance Win32_Process -Filter "ParentProcessId=${windows.targetProcess}" | Where-Object { $_.CommandLine -match ' files$' }).ProcessId
      $token = [IntPtr]::Zero; $used = 0; $data = New-Object byte[] 1024
      if (![Alr.Native]::OpenProcessToken((Get-Process -Id $id).Handle, 8, [ref]$token)) { exit 1 }
      if (![Alr.Native]::GetTokenInformation($token, 3, $data, 1024, [ref]$used)) { exit 1 }
      "$([BitConverter]::ToUInt32($data, 0)) $([BitConverter]::ToUInt32($data, 4))"
      $me = [Security.Principal.WindowsIdentity]::GetCurrent()
      $normal = if (([Security.Principal.WindowsPrincipal]$me).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { 'S-1-5-32-544' } else { $me.User.Value }
      [IO.File]::GetAccessControl('${path}').GetOwner([Security.Principal.SecurityIdentifier]).Value -eq $normal
      [IO.File]::GetAccessControl('${old}').GetOwner([Security.Principal.SecurityIdentifier]).Value -eq $me.User.Value`;
    expect((await powershell(script)).split("\n")).toEqual(["1 23", "True", "True"]);
  } finally {
    await windows.stop();
  }
});
