import { expect, test } from "bun:test";
import { join } from "node:path";
import { Rig, withoutAlias } from "./rig";

const windows = process.platform === "win32";

async function powershell(script: string) {
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script], {
    // With the module path of PowerShell 7, Windows PowerShell cannot load its own modules.
    env: { ...process.env, PSModulePath: undefined }, stdin: "ignore", stdout: "pipe", stderr: "inherit",
  });
  const out = (await new Response(child.stdout).text()).trim();
  return { out, code: await child.exited };
}

test.if(windows)("only the account of the Broker has rights on its pipe, and it is the owner", async () => {
  const rig = await Rig.start();
  try {
    await rig.alr("ping", rig.address);
    const name = rig.endpoint.replace("\\\\.\\pipe\\", "");
    const { out } = await powershell(`
      $pipe = New-Object IO.Pipes.NamedPipeClientStream '.', '${name}'
      $pipe.Connect(5000)
      $pipe.GetAccessControl().GetSecurityDescriptorSddlForm('Access, Owner')
      [Security.Principal.WindowsIdentity]::GetCurrent().User.Value`);
    const [rights, user] = out.split(/\r?\n/);
    expect(withoutAlias(rights!, user!)).toBe(`O:${user}D:P(A;;FA;;;${user})`);
  } finally {
    await rig.stop();
  }
});

// These two need another account, so only CI runs them. On Linux the other user is root, because the
// file permissions do not stop root.
test.if(!windows && process.env.ALR_SUDO_TESTS === "1")("the Broker refuses root", async () => {
  const rig = await Rig.start();
  try {
    await rig.alr("ping", rig.address);
    const script = join(import.meta.dir, "other_user_client.ts");
    const child = Bun.spawn(["sudo", "-n", process.execPath, script, rig.endpoint], { stdout: "pipe", stderr: "inherit" });
    expect(await new Response(child.stdout).text()).toBe("connected\nclosed with no packet\n");
    expect((await rig.alr("ping", rig.address)).code).toBe(0);
  } finally {
    await rig.stop();
  }
});

const other = process.env.ALR_OTHER_USER;
test.if(windows && other !== undefined)("the pipe refuses another account", async () => {
  const rig = await Rig.start();
  try {
    await rig.alr("ping", rig.address);
    const name = rig.endpoint.replace("\\\\.\\pipe\\", "");
    // Exit code 5: the access was refused. The first run proves that the script can connect.
    const connect = `try { (New-Object IO.Pipes.NamedPipeClientStream '.', '${name}').Connect(5000); exit 0 }
      catch { if ($_.Exception.GetBaseException() -is [UnauthorizedAccessException]) { exit 5 }; exit 6 }`;
    expect((await powershell(connect)).code).toBe(0);
    const encoded = Buffer.from(connect, "utf16le").toString("base64");
    const { code } = await powershell(`
      $password = ConvertTo-SecureString $env:ALR_OTHER_PASSWORD -AsPlainText -Force
      $account = New-Object Management.Automation.PSCredential '${other}', $password
      $process = Start-Process powershell.exe -Credential $account -WorkingDirectory C:\\ -PassThru -Wait \`
        -ArgumentList '-NoProfile', '-NonInteractive', '-EncodedCommand', '${encoded}'
      exit $process.ExitCode`);
    expect(code).toBe(5);
  } finally {
    await rig.stop();
  }
});
