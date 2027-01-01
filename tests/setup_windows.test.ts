import { afterEach, beforeEach, expect, test } from "bun:test";
import { cpSync, mkdirSync, mkdtempSync, readdirSync, rmSync } from "node:fs";
import { networkInterfaces, tmpdir } from "node:os";
import { join } from "node:path";
import { program, Rig, run } from "./rig";

// The parts of an installation that need no administrator. The tests of setup.ps1 only load its functions.
// tests/install_windows.test.ts does the rest.
const windows = process.platform === "win32";

export async function powershell(script: string, env: Record<string, string> = {}) {
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script], {
    env: { ...process.env, ...env }, stdin: "ignore", stdout: "pipe", stderr: "pipe",
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited]);
  return { out: out.trim(), err, code };
}

let root: string;
beforeEach(() => void (root = mkdtempSync(join(tmpdir(), "alr \u03a9-setup-"))));
afterEach(() => rmSync(root, { recursive: true, force: true }));

const ownSid = async () =>
  (await powershell("[Security.Principal.WindowsIdentity]::GetCurrent().User.Value")).out;

async function withAccount(account: string, check: (rig: Rig) => Promise<void>) {
  const rig = await Rig.start();
  try {
    await rig.stopTarget();
    rig.targetEnv = { ALR_ACCOUNT: account };
    await rig.startTarget();
    await check(rig);
  } finally {
    await rig.stop();
  }
}

test.if(windows)("a command in the account of the Target Tool itself needs no other logon", () => ownSid().then((sid) =>
  withAccount(sid, async (rig) => {
    expect(await rig.alr("run", rig.address, "'works'")).toMatchObject({ code: 0, err: "" });
  })));

test.if(windows)("a command never runs in a wrong account", () =>
  // LOCAL SERVICE. Only the system can start a command for another account.
  withAccount("S-1-5-19", async (rig) => {
    const result = await rig.alr("run", rig.address, "whoami");
    expect(result).toMatchObject({ code: 255, out: "" });
    expect(result.err).toContain("in the account of the person who did the setup");
  }));

test.if(windows)("a wrong account stops the Target Tool", async () => {
  const result = await run("alr-target", ["run", "--state", join(root, "state"), "--address", "127.0.0.1", "--port", "0", "--account", "nobody"]);
  expect(result).toEqual({ code: 255, out: "", err: "error: The account is not correct.\n" });
});

test.if(windows)("a person cannot start the service in a terminal", async () => {
  const result = await run("alr-target", ["service", "--state", join(root, "state"), "--address", "127.0.0.1", "--port", "0"]);
  expect(result).toEqual({
    code: 255, out: "", err: "error: Only the service manager can start the service. Use alr-target run.\n" });
});

test.if(windows)("the files of an installed Target Tool are for the system and the administrators only", async () => {
  cpSync(program("alr-target"), join(root, "alr-target.exe"));
  // Without administrator rights it cannot use its own new folder, so only the rights of the folder count here.
  await Bun.spawn([join(root, "alr-target.exe"), "key"], { stdin: "ignore", stdout: "ignore", stderr: "ignore" }).exited;
  const { out, err } = await powershell(`
    [IO.Directory]::GetAccessControl($env:ALR_FOLDER, 'Access').GetSecurityDescriptorSddlForm('Access')
    & icacls.exe $env:ALR_FOLDER /reset /T /C /Q | Out-Null`, { ALR_FOLDER: join(root, "state") });
  expect(err).toBe("");
  expect(out).toBe("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)");
});

const setup = join(import.meta.dir, "../kit/setup.ps1");

/** Loads the functions of setup.ps1 and runs <script>. The first call must be a dot, or it would install. */
async function functions(script: string, input = "", env: Record<string, string> = {}) {
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command",
    `. $env:ALR_SETUP; try { ${script} } catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }`], {
    env: { ...process.env, ALR_SETUP: setup, ALR_ROOT: root, ALR_SOURCE: program("alr-target"), ALR_TEST_PASSWORD_INPUT: "1", ...env },
    stdin: new Blob([input]), stdout: "pipe", stderr: "pipe",
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited]);
  return { out: out.trim().replaceAll("\r\n", "\n"), err: err.trim(), code };
}

test.if(windows)("the setup asks for administrator rights", async () => {
  const { out } = await powershell(
    "([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole('Administrators')");
  const result = await functions("Assert-System");
  if (out === "True") expect(result).toEqual({ code: 0, out: "", err: "" });
  else expect(result.err).toStartWith("Administrator rights are necessary.");
});

test.if(windows)("a second setup finds the port and the account in the service", async () => {
  const result = await functions(`
    $text = New-ServiceCommand 'C:\\Program Files\\alr\\alr-target.exe' 47999 'S-1-5-21-1-2-3-1001'; $text
    $new = Read-ServiceCommand $text; "$($new.Port) $($new.Sid)"
    $none = Read-ServiceCommand ''; "$($none.Port)[$($none.Sid)]"`);
  expect(result).toEqual({ code: 0, err: "", out:
    '"C:\\Program Files\\alr\\alr-target.exe" service --port 47999 --account S-1-5-21-1-2-3-1001\n47999 S-1-5-21-1-2-3-1001\n0[]' });
});

test.if(windows)("the setup replaces a program that runs, and deletes the old one later", async () => {
  const install = "Install-Program $env:ALR_SOURCE $env:ALR_ROOT";
  const installed = join(root, "alr-target.exe");
  expect(await functions(install)).toEqual({ code: 0, err: "", out: installed });
  const child = Bun.spawn([installed, "run", "--state", join(root, "s"), "--address", "127.0.0.1", "--port", "0"],
    { stdin: "ignore", stdout: "pipe", stderr: "ignore" });
  try {
    await child.stdout.getReader().read();
    expect(await functions(install)).toEqual({ code: 0, err: "", out: installed });
    expect(child.exitCode).toBeNull();
    expect(readdirSync(root).filter((name) => name.includes(".old-")).length).toBe(1);
  } finally {
    child.kill();
    await child.exited;
  }
  expect((await functions(install)).code).toBe(0);
  expect(readdirSync(root).filter((name) => name.endsWith(".exe"))).toEqual(["alr-target.exe"]);
});

test.if(windows)("the removal deletes a folder whose program still runs", async () => {
  const folder = join(root, "installed");
  mkdirSync(join(folder, "state"), { recursive: true });
  cpSync(program("alr-target"), join(folder, "alr-target.exe"));
  const child = Bun.spawn([join(folder, "alr-target.exe"), "run", "--state", join(folder, "state"), "--address", "127.0.0.1", "--port", "0"],
    { stdin: "ignore", stdout: "pipe", stderr: "ignore" });
  await child.stdout.getReader().read();
  expect(await functions("$folder = Join-Path $env:ALR_ROOT 'installed'; Stop-ProgramProcess $folder; Remove-Folder $folder"))
    .toEqual({ code: 0, err: "", out: "" });
  await child.exited;
  expect(readdirSync(root)).toEqual([]);
});

test.if(windows)("an older Setup Kit keeps the newer program", async () => {
  cpSync(program("alr-target"), join(root, "alr-target.exe"));
  const { out, code } = await functions(`
    function Get-ProgramVersion($Program) { if ($Program -like '*.new.exe') { [version]'0.1.0' } else { [version]'0.10.0' } }
    Install-Program $env:ALR_SOURCE $env:ALR_ROOT`);
  expect(code).toBe(0);
  expect(out).toContain("The installed version 0.10.0 is newer than the version 0.1.0 of this Setup Kit, so it stays.");
  expect(readdirSync(root)).toEqual(["alr-target.exe"]);
});

// A program that PowerShell 7 started gives its module path to the setup. An agent can be such a program.
test.if(windows)("the setup finds the modules of Windows with the module path of another PowerShell", async () => {
  mkdirSync(join(root, "NetSecurity"));
  await Bun.write(join(root, "NetSecurity", "NetSecurity.psd1"),
    "@{ ModuleVersion = '9.0'; PowerShellVersion = '7.0'; FunctionsToExport = 'Get-NetFirewallRule' }");
  const { out, err } = await functions("Get-NetFirewallRule -Name alr-no-rule -ErrorAction SilentlyContinue; 'found'", "", {
    PSModulePath: root + ";" + process.env.PSModulePath,
  });
  expect({ out, err }).toEqual({ out: "found", err: "" });
});

test.if(windows)("the setup repairs the rights of the folders", async () => {
  mkdirSync(join(root, "state"));
  await Bun.write(join(root, "state", "file"), "");
  mkdirSync(join(root, "other"));
  const { out, err } = await functions(`
    $file = Join-Path $env:ALR_ROOT 'state\\file'
    $own = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    # Windows writes the built-in Administrator as LA.
    $name = if ($own.EndsWith('-500')) { 'LA' } else { $own }
    # The own account stays in the list, so that this test can delete the folder.
    Set-FolderRights $env:ALR_ROOT ($StateRights + "(A;OICI;FA;;;$own)")
    [IO.Directory]::GetAccessControl($env:ALR_ROOT).GetSecurityDescriptorSddlForm('Access').Replace(";;;$name)", ';;;OWN)')
    [IO.File]::GetAccessControl($file).GetSecurityDescriptorSddlForm('Access').Replace(";;;$name)", ';;;OWN)')
    $other = Join-Path $env:ALR_ROOT 'other'
    Set-FolderRights $other "D:P(A;OICI;FA;;;$own)"
    Set-FolderRights $env:ALR_ROOT ($ProgramRights + "(A;OICI;FA;;;$own)") 'other'
    [IO.Directory]::GetAccessControl($other).GetSecurityDescriptorSddlForm('Access').Replace(";;;$name)", ';;;OWN)')`);
  expect(err).toBe("");
  expect(out).toBe("D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;OWN)\nD:AI(A;ID;FA;;;SY)(A;ID;FA;;;BA)(A;ID;FA;;;OWN)\nD:PAI(A;OICI;FA;;;OWN)");
});

test.if(windows)("the setup shows each address of this PC", async () => {
  const own = Object.values(networkInterfaces()).flat()
    .filter((entry) => entry!.family === "IPv4" && !entry!.internal && !entry!.address.startsWith("169.254."))
    .map((entry) => entry!.address);
  const shown = await functions("Get-LocalAddress");
  expect(shown.err).toBe("");
  expect(shown.out.split("\n").filter(Boolean).sort()).toEqual(own.sort());
});

test.if(windows)("the short test of the setup accepts only the Target Tool with the key of this PC", async () => {
  const [rig, other] = [await Rig.start(), await Rig.start()];
  const program = Bun.listen({ hostname: "127.0.0.1", port: 0, socket: { data() {} } });
  const check = (port: number) => functions(`Test-Target $env:ALR_SOURCE '${rig.target}' 127.0.0.1 ${port} 2`);
  try {
    expect(await check(rig.port)).toEqual({ code: 0, out: "", err: "" });
    expect(await check(other.port)).toEqual({ code: 1, out: "",
      err: `Test failed on 127.0.0.1:${other.port}: Another program or another Target Tool uses the port.` });
    const wrong = await check(program.port);
    expect(wrong.code).toBe(1);
    expect(wrong.err).toStartWith(`Test failed on 127.0.0.1:${program.port}: `);
    await rig.stopTarget();
    expect((await check(rig.port)).err).toBe(`Test failed on 127.0.0.1:${rig.port}: No program listens on this port.`);
  } finally {
    program.stop(true);
    await rig.stop();
    await other.stop();
  }
}, 120_000);

test.if(windows)("the setup asks three times for the Tools Password", async () => {
  const result = await functions("Set-ToolsPassword $env:ALR_SOURCE", "short\n".repeat(3));
  expect(result.code).toBe(1);
  expect(result.err.match(/12 characters/g)?.length).toBe(3);
  expect(result.err).toEndWith("The Tools Password is not set. Run the setup again.");
});
