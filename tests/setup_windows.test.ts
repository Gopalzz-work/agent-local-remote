import { afterEach, beforeEach, expect, test } from "bun:test";
import { cpSync, mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { program, Rig, run } from "./rig";

// The parts of an installation that need no administrator. tests/install_windows.test.ts does the rest.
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
