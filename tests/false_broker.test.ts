// On Windows, each account can see the names of the pipes, and can make a pipe with the name of a Broker that ended.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { Rig } from "./rig";

const windows = process.platform === "win32";
const ADMINISTRATORS = "S-1-5-32-544";
/** Only such an account can make a pipe with another owner with no second account. CI has one. */
const administrator = windows && Bun.spawnSync(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
  `([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.SecurityIdentifier]'${ADMINISTRATORS}')`],
  { stdin: "ignore" }).stdout.toString().trim() === "True";

let rig: Rig;
let pipe: Bun.Subprocess<"ignore", "pipe", "inherit"> | undefined;
beforeEach(async () => {
  if (windows) rig = await Rig.start();
});
afterEach(async () => {
  pipe?.kill();
  await pipe?.exited;
  pipe = undefined;
  if (windows) await rig.stop();
});

/** Stops the Broker as a crash does: its file stays. Then makes a pipe with its name. Each line of the result is the
 * number of bytes that one client sent first. */
async function falseBroker(owner: string) {
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  const endpoint = rig.endpoint;
  expect((await rig.alr("stop")).code).toBe(0);
  writeFileSync(join(rig.controller, "broker.endpoint"), endpoint);
  pipe = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", `
    $user = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $rights = New-Object IO.Pipes.PipeSecurity
    $rights.AddAccessRule((New-Object IO.Pipes.PipeAccessRule $user, 'FullControl', 'Allow'))
    if ('${owner}') { $rights.SetOwner([Security.Principal.SecurityIdentifier]'${owner}') } else { $rights.SetOwner($user) }
    $pipe = New-Object IO.Pipes.NamedPipeServerStream '${endpoint.replace("\\\\.\\pipe\\", "")}', 'InOut', 1, 'Byte', 'None', 65536, 65536, $rights
    [Console]::Out.WriteLine('ready')
    $bytes = New-Object byte[] 65536
    while ($true) {
      try { $pipe.WaitForConnection(); [Console]::Out.WriteLine($pipe.Read($bytes, 0, 65536)) } catch { [Console]::Out.WriteLine(0) }
      $pipe.Disconnect()
    }`], { stdin: "ignore", stdout: "pipe", stderr: "inherit" });
  const reader = pipe.stdout.getReader();
  let text = "";
  const next = async () => {
    while (!text.includes("\n")) text += new TextDecoder().decode((await reader.read()).value);
    const line = text.slice(0, text.indexOf("\n")).trim();
    text = text.slice(text.indexOf("\n") + 1);
    return line;
  };
  expect(await next()).toBe("ready");
  return next;
}

const script = "console.log(await $`echo real`.text())";

// It proves that the false Broker of the next test works.
test.if(windows)("alr uses a pipe of its own account", async () => {
  const next = await falseBroker("");
  expect((await rig.alr("run", rig.address, "echo real")).out.trim()).toBe("real");
  expect(Number(await next())).toBeGreaterThan(0);
});

test.if(administrator)("alr and a Script send nothing to a pipe of another owner", async () => {
  let next = await falseBroker(ADMINISTRATORS);
  expect((await rig.alr("run", rig.address, "echo real")).out.trim()).toBe("real");
  expect(await next()).toBe("0");
  pipe!.kill();
  await pipe!.exited;
  next = await falseBroker(ADMINISTRATORS);
  // "alr script" starts a correct Broker. The Script stops it and gets the name of the false one again. If the correct
  // one still runs, no other Broker can start.
  const name = rig.endpoint;
  const lines = "require('node:child_process').spawnSync(" + JSON.stringify(rig.cli) + ", ['stop']); const file = Bun.file(process.env.ALR_STATE_DIR + '/broker.endpoint'); await Bun.write(file, " + JSON.stringify(name) + ");";
  const result = await rig.alrInput(lines + script, "script", rig.address);
  expect(result.out.trim()).toBe("real");
  // alr script, the check of the library, and alr ping.
  for (let i = 0; i < 3; i++) expect(await next()).toBe("0");
});

test.if(windows)("the check for the Script library fails if the Broker ended before the library connected", async () => {
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  for (const ends of [false, true]) {
    const check = rig.open("broker-check");
    const reader = check.stdout.getReader();
    expect(new TextDecoder().decode((await reader.read()).value)).toBe(rig.endpoint + "\n");
    if (ends) await rig.alr("stop");
    check.stdin.write("\n");
    await check.stdin.end();
    const { value } = await reader.read();
    expect(value ? new TextDecoder().decode(value) : "").toBe(ends ? "" : "same\n");
    expect(await check.exited).toBe(ends ? 255 : 0);
  }
});

test.if(windows)("a Script works after its Broker ended", async () => {
  const lines = "const { spawnSync } = require('node:child_process'); console.log(await $`echo one`.text());"
    + "spawnSync(" + JSON.stringify(rig.cli) + ", ['stop']); await Bun.sleep(200);";
  const result = await rig.alrInput(lines + script, "script", rig.address);
  expect({ ...result, out: result.out.split(/\s+/).filter(Boolean) }).toEqual({ code: 0, out: ["one", "real"], err: "" });
});
