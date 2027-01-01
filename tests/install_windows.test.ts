import { afterAll, expect, test } from "bun:test";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { run } from "./rig";
import { controller, NEXT, OLD } from "./versions";

// A real installation: a service, a firewall rule and files in "Program Files". Only a disposable PC can run
// it, as administrator: ALR_INSTALL_TESTS=1. ALR_OTHER_USER and ALR_OTHER_PASSWORD name a second account that
// is a normal user and never logged in. The tests depend on each other, in this order.
const install = process.platform === "win32" && process.env.ALR_INSTALL_TESTS === "1";
const step = (name: string, action: () => Promise<void>) => test.if(install)(name, action, 180_000);

const PASSWORD = "correct horse battery";
const other = process.env.ALR_OTHER_USER ?? "";
const root = install ? mkdtempSync(join(tmpdir(), "alr-install-")) : "";
const env = { ALR_STATE_DIR: join(root, "controller") };
const alr = (...args: string[]) => run("alr", args, env);
let address = "";

/** With the module path of PowerShell 7, Windows PowerShell cannot load its own modules. setup.ps1 corrects this itself. */
async function powershell(args: string[], input = "") {
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", ...args], {
    env: {
      ...process.env, ALR_TEST_PASSWORD_INPUT: "1",
      PSModulePath: args[0] === "-Command" ? undefined : process.env.PSModulePath,
    },
    stdin: new Blob([input]), stdout: "pipe", stderr: "pipe",
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited]);
  return { out: out.trim().replaceAll("\r\n", "\n"), err, code };
}
const command = async (script: string) => {
  const result = await powershell(["-Command", `$ErrorActionPreference = 'Stop'; ${script}`]);
  expect(result).toMatchObject({ code: 0, err: "" });
  return result.out;
};
const setup = (input: string, ...args: string[]) =>
  powershell(["-File", join(root, "kit", "setup.ps1"), ...args], input);

/** The account of a command, its administrator rights, its home folder and its registry. */
const ACCOUNT = `$me = [Security.Principal.WindowsIdentity]::GetCurrent()
  $me.Name
  ([Security.Principal.WindowsPrincipal]$me).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
  $env:USERPROFILE
  # Without this key, Windows uses the registry of the system for HKCU.
  Test-Path "Registry::HKEY_USERS\\$($me.User.Value)\\Software"
  (Get-Location).Path`;

afterAll(async () => {
  if (!install) return;
  await alr("stop");
  await powershell(["-Command", `
    Stop-Service alr -Force -ErrorAction SilentlyContinue; sc.exe delete alr | Out-Null
    Remove-NetFirewallRule -Name alr-target -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath "$env:ProgramFiles\\alr" -Recurse -Force -ErrorAction SilentlyContinue`]);
  rmSync(root, { recursive: true, force: true });
});

step("the setup installs the Target Tool and shows the address and the test", async () => {
  expect(await alr("kit", join(root, "kit"))).toMatchObject({ code: 0 });
  const result = await setup(`${PASSWORD}\n${PASSWORD}\n`);
  expect(result).toMatchObject({ code: 0, err: "" });
  expect(result.out).toContain("Test passed: the Target Tool answers on port 47820.");
  address = /alr connect (\d+\.\d+\.\d+\.\d+)$/.exec(result.out)?.[1] ?? "";
  expect(address).not.toBe("");
});

step("the service starts with the system, and the firewall permits only the local network", async () => {
  expect(await command("$s = Get-CimInstance Win32_Service -Filter \"Name='alr'\"; \"$($s.State) $($s.StartMode) $($s.StartName)\""))
    .toBe("Running Auto LocalSystem");
  expect(await command(`$r = Get-NetFirewallRule -Name alr-target
    "$($r.Enabled) $($r.Direction) $($r.Action) $(($r | Get-NetFirewallPortFilter).LocalPort) $(($r | Get-NetFirewallAddressFilter).RemoteAddress)"`))
    .toBe("True Inbound Allow 47820 LocalSubnet");
});

step("only administrators and the system can change the files", async () => {
  const rights = (path: string) => command(`[IO.Directory]::GetAccessControl("$env:ProgramFiles\\${path}").GetSecurityDescriptorSddlForm('Access')`);
  expect(await rights("alr")).toMatch(/^D:P(AI)?\(A;OICI;FA;;;SY\)\(A;OICI;FA;;;BA\)\(A;OICI;0x1200a9;;;BU\)$/);
  expect(await rights("alr\\state")).toMatch(/^D:P(AI)?\(A;OICI;FA;;;SY\)\(A;OICI;FA;;;BA\)$/);
  if (!other) return;
  // Exit code 5: the access was refused each time.
  // Windows permits only 1024 characters for the command line of another account, so the script is in a file.
  const script = join(process.env.PUBLIC!, `alr-${crypto.randomUUID()}.ps1`);
  writeFileSync(script, `$ErrorActionPreference = 'Stop'; $refused = 0
    foreach ($try in { [IO.File]::ReadAllText("$env:ProgramFiles\\alr\\state\\identity.pem") },
                     { [IO.File]::WriteAllText("$env:ProgramFiles\\alr\\x.txt", 'x') },
                     { [IO.File]::OpenWrite("$env:ProgramFiles\\alr\\alr-target.exe") }) {
      try { & $try | Out-Null } catch { if ($_.Exception.GetBaseException() -is [UnauthorizedAccessException]) { $refused++ } } }
    if ($refused -eq 3) { exit 5 } else { exit 6 }`);
  const code = await command(`
    $password = ConvertTo-SecureString $env:ALR_OTHER_PASSWORD -AsPlainText -Force
    $account = New-Object Management.Automation.PSCredential '${other}', $password
    (Start-Process powershell.exe -Credential $account -WorkingDirectory C:\\ -PassThru -Wait -ArgumentList '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', '${script}').ExitCode`).finally(() => rmSync(script));
  expect(code).toBe("5");
});

step("a Controller connects, and commands run as the person with administrator rights", async () => {
  const child = Bun.spawn([join(process.env.ALR_BIN!, "alr.exe"), "connect", address], {
    env: { ...process.env, ...env, ALR_TEST_PASSWORD_INPUT: "1" }, stdin: new Blob([`${PASSWORD}\n`]), stdout: "inherit", stderr: "inherit" });
  expect(await child.exited).toBe(0);
  const result = await alr("run", address, ACCOUNT);
  expect(result).toMatchObject({ code: 0, err: "" });
  const [name, administrator, home, registry, folder] = result.out.trim().split(/\r?\n/);
  expect(name).toBe(await command("[Security.Principal.WindowsIdentity]::GetCurrent().Name"));
  expect(administrator).toBe("True");
  const expected = await command("$env:USERPROFILE");
  expect([home, folder]).toEqual([expected, expected]);
  expect(registry).toBe("True");
  // For the person who reads the log: this shows if the runner has a logged-in session.
  console.log("session:", (await alr("run", address, "(Get-Process -Id $PID).SessionId; whoami /groups | Select-String 'S-1-16'")).out);
  expect(await alr("run", address, "[Console]::Error.Write('e'); [Console]::In.ReadToEnd(); exit 7")).toMatchObject({ code: 7, err: "e" });
});

step("a long command becomes a Job, and it continues as the person after a restart of the service", async () => {
  const long = await alr("run", address, "--limit", "1", "'one'; Start-Sleep 10; [Security.Principal.WindowsIdentity]::GetCurrent().Name");
  expect(long.code).toBe(255);
  const [, number, position] = /It is now Job (\d+)\. .* --from (\d+) --follow\r?\n$/.exec(long.err)!;
  await command("Restart-Service alr");
  let result = await alr("job", "read", address, number!, "--from", position!, "--follow");
  for (let i = 0; i < 60 && result.code !== 0; i++) {
    await Bun.sleep(500);
    result = await alr("job", "read", address, number!, "--from", position!, "--follow");
  }
  expect(result).toMatchObject({ code: 0, err: "" });
  expect((long.out + result.out).trim()).toBe("one\r\n" + await command("[Security.Principal.WindowsIdentity]::GetCurrent().Name"));
});

step("processes and services use the rights of the service, not of the person", async () => {
  const fields = (out: string, name: string, field: string) => {
    const [head, ...lines] = out.trimEnd().split("\n").map((line) => line.split("\t"));
    return lines.find((line) => line[head!.indexOf("name")] === name)?.[head!.indexOf(field)];
  };
  const processes = await alr("--full", "ps", address);
  expect(processes).toMatchObject({ code: 0, err: "" });
  // The helper is a process of the system. A command of the agent is a process of the person.
  expect(fields(processes.out, "alr-target.exe", "user")).toBe("NT AUTHORITY\\SYSTEM");
  const helpers = processes.out.split("\n").filter((line) => line.includes(" system ") && line.includes("alr-target.exe"));
  expect(helpers.length).toBeGreaterThan(0);
  for (const line of helpers) expect(line).toContain("NT AUTHORITY\\SYSTEM");

  const services = await alr("--full", "services", address);
  expect(fields(services.out, "alr", "state")).toBe("running");
  for (const action of ["stop", "restart"]) {
    const { code, err } = await alr("service", address, action, "alr");
    expect(code).toBe(255);
    expect(err).toContain("This service is the Target Tool");
  }
  expect((await alr("ping", address)).code).toBe(0);
});

step("a second setup changes the port and keeps the access list", async () => {
  // The process that waits for the next command ends a moment after the service.
  await command("Stop-Service alr; while (Get-Process alr-target -ErrorAction Ignore) { Start-Sleep -Milliseconds 100 }; Remove-NetFirewallRule -Name alr-target; Set-Content \"$env:ProgramFiles\\alr\\alr-target.exe\" 'damaged'");
  expect(await setup("", "-Port", "47999")).toMatchObject({ code: 0, err: "" });
  const place = `${address}:47999`;
  expect(await alr("run", place, "'works'")).toMatchObject({ code: 0, out: "works\r\n" });
  // Without the option, the port stays.
  const third = await setup("");
  expect(third).toMatchObject({ code: 0, err: "" });
  expect(third.out).toContain("port 47999");
  expect((await alr("run", place, "'works'")).code).toBe(0);
});

/** Files that only the system and the administrators can use. The function returns their state. */
const closedFolder = () => join(root, "closed");
const closedState = () => command(`Get-ChildItem -LiteralPath '${closedFolder()}' -Recurse | Sort-Object FullName |
  ForEach-Object { "$($_.Name) $($_.GetAccessControl().GetSecurityDescriptorSddlForm('Access, Owner'))"; if (!$_.PSIsContainer) { Get-Content -LiteralPath $_.FullName } }`);

step("operations on files have only the rights of the person, also through a link", async () => {
  if (!other) return;
  // The person is a normal user here.
  expect(await setup("", "-Port", "47820", "-Account", other)).toMatchObject({ code: 0 });
  await command(`$folder = New-Item -ItemType Directory '${closedFolder()}\\inner'
    $rights = New-Object Security.AccessControl.DirectorySecurity
    $rights.SetSecurityDescriptorSddlForm('D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)', 'Access')
    [IO.Directory]::SetAccessControl('${closedFolder()}', $rights)
    Set-Content '${closedFolder()}\\file' 'secret'; Set-Content '${closedFolder()}\\inner\\file' 'secret'`);
  // A junction needs no right on the other side.
  const made = await alr("run", address, `$own = New-Item -ItemType Directory "$env:USERPROFILE\\alr-own"
    Set-Content "$own\\mine" 'mine'; cmd /c mklink /J "$own\\out" '${closedFolder()}' | Out-Null; $own.FullName`);
  expect(made).toMatchObject({ code: 0, err: "" });
  const own = made.out.trim();
  const here = join(root, "here");
  await command(`New-Item -ItemType Directory '${here}' | Out-Null; Set-Content '${here}\\mine' 'mine'`);
  const before = await closedState();
  const operations = [
    ["read", address, `${own}\\out\\file`],
    ["write", address, `${own}\\out\\file`],
    ["write", address, `${own}\\out\\new`],
    ["edit", address, `${own}\\out\\file`, "--version", "0000000000000000", "--old", "secret", "--new", "bad"],
    ["list", address, `${own}\\out\\inner`],
    ["find", address, `${own}\\out\\inner`, "*"],
    ["search", address, `${own}\\out\\file`, "secret"],
    ["move", address, `${own}\\mine`, `${own}\\out\\moved`],
    ["move", address, `${own}\\out\\file`, `${own}\\moved`],
    ["delete", address, `${own}\\out\\file`],
    ["delete", address, `${own}\\out\\inner`, "--folder"],
    ["push", address, join(here, "mine"), `${own}\\out\\new`],
    ["push", address, here, `${own}\\out\\new`],
    ["pull", address, `${own}\\out\\file`, join(here, "pulled")],
    ["pull", address, `${own}\\out\\inner`, join(here, "pulled")],
  ];
  for (const args of operations) {
    const { code, err } = await alr(...args);
    expect({ args, code, err }).toEqual({ args, code: 255, err: expect.stringContaining("does not permit this access") });
  }
  expect(await closedState()).toBe(before);
  // A new file belongs to the person.
  expect(await alr("push", address, here, `${own}\\new`)).toMatchObject({ code: 0 });
  expect((await command(`[IO.File]::GetAccessControl('${own}\\new\\mine').GetOwner([Security.Principal.NTAccount]).Value`)).toLowerCase()).toEndWith(`\\${other}`);
});

step("commands run in the background for a person who is not logged in", async () => {
  if (!other) return;
  await command(`Add-LocalGroupMember -SID S-1-5-32-544 -Member '${other}'`);
  const result = await setup("", "-Port", "47820", "-Account", other);
  expect(result).toMatchObject({ code: 0, err: "" });
  const answer = await alr("run", address, `${ACCOUNT}; (Get-Process -Id $PID).SessionId`);
  expect(answer).toMatchObject({ code: 0, err: "" });
  const [name, administrator, home, registry, folder, session] = answer.out.trim().split(/\r?\n/);
  expect(name!.toLowerCase()).toEndWith(`\\${other}`);
  expect([administrator, session]).toEqual(["True", "0"]);
  expect(home!.toLowerCase()).toContain(other);
  expect(folder).toBe(home);
  expect(registry).toBe("True");
  // An administrator has a privilege for backups, and it is turned on in such a logon. It must not open a file of the system.
  const file = join(root, "system-only");
  const rights = (text: string) => command(`$rights = New-Object Security.AccessControl.FileSecurity
    $rights.SetSecurityDescriptorSddlForm('${text}', 'Access'); [IO.File]::SetAccessControl('${file}', $rights)`);
  await command(`Set-Content '${file}' 'secret'`);
  await rights("D:P(A;;FA;;;SY)");
  const refused = await alr("read", address, file);
  await rights("D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;OW)");
  expect(refused).toMatchObject({ code: 255, err: expect.stringContaining("does not permit this access") });
  expect((await alr("read", address, file)).out.trim()).toBe("secret");
  // An administrator is not the owner of a new file. The normal programs of the person could then change its rights.
  expect(await alr("push", address, file, join(root, "pushed"))).toMatchObject({ code: 0 });
  expect(await command(`[IO.File]::GetAccessControl('${join(root, "pushed")}').GetOwner([Security.Principal.SecurityIdentifier]).Value`)).toBe("S-1-5-32-544");
});

step("the service works again after a restart", async () => {
  await command("Restart-Service alr");
  expect((await alr("ping", address)).code).toBe(0);
});

step("a newer Controller updates the service, a Job continues, and a version that does not start has no effect", async () => {
  const version = () => command('& "$env:ProgramFiles\\alr\\alr-target.exe" --version');
  const service = () => command("$s = Get-CimInstance Win32_Service -Filter \"Name='alr'\"; \"$($s.State) $($s.ProcessId)\"");
  const newer = (kind: "next" | "broken") => {
    const cli = controller(root, "next", kind);
    return (...args: string[]) => run(cli, args, env);
  };
  const [broken, next] = [newer("broken"), newer("next")];
  const job = (await alr("job", "start", address, "Start-Sleep 10; 'released'")).out.trim();
  const before = await service();
  expect(await broken("run", address, "'works'")).toMatchObject({ code: 0, out: "works\r\n" });
  expect(await version()).toBe(`alr-target ${OLD}`);
  await next("stop");
  expect(await next("run", address, "'works'")).toMatchObject({ code: 0, out: "works\r\n" });
  expect(await version()).toBe(`alr-target ${NEXT}`);
  expect(await command("Get-Content \"$env:ProgramFiles\\alr\\setup.ps1\" -Tail 1")).toBe("# next");
  // The service has the process number of the first process, and not of the new version.
  for (const action of ["stop", "restart"]) {
    const refused = await next("service", address, action, "alr");
    expect({ code: refused.code, err: refused.err }).toEqual({ code: 255, err: expect.stringContaining("This service is the Target Tool") });
  }
  expect((await next("ping", address)).code).toBe(0);
  // The service manager saw no change.
  expect(await service()).toBe(before);
  expect(await next("job", "wait", address, job)).toMatchObject({ code: 0 });
  expect((await next("job", "read", address, job)).out).toContain("released");
  // The stop of the service ends both processes, so the port is free for the next start.
  await command("Restart-Service alr");
  expect(await alr("run", address, "'works'")).toMatchObject({ code: 0, out: "works\r\n" });
  expect(await version()).toBe(`alr-target ${NEXT}`);
});

/** Everything that the setup makes. */
const leftovers = `
  "service: $([bool](Get-Service -Name alr -ErrorAction SilentlyContinue))"
  "rule: $([bool](Get-NetFirewallRule -Name alr-target -ErrorAction SilentlyContinue))"
  "folder: $(Test-Path "$env:ProgramFiles\\alr")"
  "processes: $(@(Get-Process -Name alr-target -ErrorAction SilentlyContinue).Count)"`;
const nothing = "service: False\nrule: False\nfolder: False\nprocesses: 0";

step("the last Controller that removes itself also removes the Target Tool", async () => {
  const other = { ALR_STATE_DIR: join(root, "controller2") };
  expect((await run("alr", ["connect", address], { ...other, ALR_TEST_PASSWORD_INPUT: "1" }, `${PASSWORD}\n`)).code).toBe(0);
  const first = await run("alr", ["remove", address], other);
  await run("alr", ["stop"], other);
  expect(first).toMatchObject({ code: 0, err: "" });
  expect(first.out).toContain("Other Controllers have access, so the Target Tool stays.");
  expect((await alr("ping", address)).code).toBe(0);

  // A Job continues without the service.
  expect(await alr("job", "start", address, "--exec", "ping.exe", "-n", "600", "127.0.0.1")).toMatchObject({ code: 0, err: "" });
  const job = "@(Get-CimInstance Win32_Process -Filter \"Name='ping.exe'\" | Where-Object { $_.CommandLine -match '-n 600' }).Count";
  for (let i = 0; i < 60 && (await command(job)) !== "1"; i++) await Bun.sleep(200);
  expect(await command(job)).toBe("1");

  // The wait for the end must work with a name too, because the Controller forgets the name.
  expect((await alr("name", address, "installed")).code).toBe(0);
  const last = await alr("remove", "installed");
  expect(last).toMatchObject({ code: 0, err: "" });
  expect(last.out).toContain("It was the last one, so the Target Tool removes itself.");
  // The service stops first, and the files are deleted a moment later.
  let left = await command(leftovers);
  for (let i = 0; i < 60 && left !== nothing; i++) {
    await Bun.sleep(500);
    left = await command(leftovers);
  }
  expect(left).toBe(nothing);
  expect(await command(job)).toBe("0");
});

step("a person can remove the Target Tool with the Setup Kit", async () => {
  expect(await setup(`${PASSWORD}\n${PASSWORD}\n`)).toMatchObject({ code: 0, err: "" });
  const result = await setup("", "-Remove");
  expect(result).toMatchObject({ code: 0, err: "" });
  expect(result.out).toContain("The Target Tool is removed.");
  expect(await command(leftovers)).toBe(nothing);
  expect((await setup("", "-Remove")).out).toBe("The Target Tool is not installed on this PC.");
});
