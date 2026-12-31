// Starts and stops real services. Each one is a service that this test installs and removes. But the
// installation changes the PC, so this file runs only with ALR_SERVICE_TESTS=1, on a PC of CI. It needs an
// administrator on Windows, or root or sudo with no password on Linux.
import { afterAll, beforeAll, expect, test } from "bun:test";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { Rig } from "./rig";

const windows = process.platform === "win32";
const enabled = process.env.ALR_SERVICE_TESTS === "1";
const sudo = windows || process.getuid!() === 0 ? [] : ["sudo", "-n"];
const main = "alr-test-main";
const second = "alr-test-second";
const target = "alr-test-target";

let rig: Rig;
let folder: string;

async function system(command: string[], { input = "", check = true } = {}) {
  const child = Bun.spawn([...sudo, ...command], { stdin: new Blob([input]), stdout: "pipe", stderr: "pipe" });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  if (check && code !== 0) throw new Error(command.join(" ") + ": " + code + " " + out + err);
}

async function install() {
  if (windows) {
    const program = join(folder, "service.exe");
    await system([join(process.env.SystemRoot!, "Microsoft.NET", "Framework64", "v4.0.30319", "csc.exe"), "/nologo",
      "/r:System.ServiceProcess.dll", "/out:" + program, join(import.meta.dir, "fixtures", "service.cs")]);
    await system(["sc.exe", "create", main, "binPath=", '"' + program + '"', "start=", "demand", "DisplayName=", "alr test service"]);
    // The second one needs the first one.
    await system(["sc.exe", "create", second, "binPath=", '"' + program + '"', "start=", "demand", "depend=", main]);
    return;
  }
  const unit = (kind: string, program: string) =>
    "[Unit]\nDescription=alr test service\n[Service]\nType=" + kind + "\nExecStart=" + program + "\n";
  await system(["tee", "/run/systemd/system/" + main + ".service"], { input: unit("simple", "/bin/sleep infinity") });
  // A masked unit has a link in /etc, and that is possible only for a file in another folder.
  // The second one always fails.
  await system(["tee", "/run/systemd/system/" + second + ".service"], { input: unit("oneshot", "/bin/false") });
  await system(["systemctl", "daemon-reload"]);
}

async function remove() {
  if (windows) {
    for (const name of [second, main]) {
      await system(["net.exe", "stop", name, "/y"], { check: false });
      await system(["sc.exe", "delete", name], { check: false });
    }
    return;
  }
  for (const name of [target, second, main]) {
    await system(["systemctl", "unmask", name], { check: false });
    await system(["systemctl", "stop", name], { check: false });
    await system(["systemctl", "reset-failed", name], { check: false });
    await system(["rm", "-f", "/run/systemd/system/" + name + ".service"]);
  }
  await system(["systemctl", "daemon-reload"]);
}

beforeAll(async () => {
  if (!enabled) return;
  folder = mkdtempSync(join(tmpdir(), "alr-services-"));
  rig = await Rig.start();
  await rig.stopTarget();
  rig.targetPrefix = sudo;
  await rig.startTarget();
  await install();
}, 60_000);
afterAll(async () => {
  if (!enabled) return;
  await remove();
  await rig.stop();
  rmSync(folder, { recursive: true });
}, 60_000);

const change = (action: string, name: string) => rig.alr("service", rig.address, action, name);

function rows(out: string) {
  const [head, ...lines] = out.trimEnd().split("\n").map((line) => line.split("\t"));
  return lines.map((line) => Object.fromEntries(line.map((value, i) => [head![i]!, value])));
}

/** The answer has the new state of the service, and the list then has the same. */
async function expectState(result: { code: number | null; out: string; err: string }, state: string) {
  expect({ code: result.code, err: result.err }).toEqual({ code: 0, err: "" });
  const [row] = rows(result.out);
  expect(row).toMatchObject({ name: main, state, start: "manual", title: "alr test service" });
  const list = await rig.alr("--full", "services", rig.address);
  expect(rows(list.out).find((item) => item.name === main)).toEqual(row!);
  return Number(row!.process);
}

test.if(enabled)("start, restart and stop change the service", async () => {
  const first = await expectState(await change("start", main), "running");
  expect(first).toBeGreaterThan(0);
  expect(await expectState(await change("start", main), "running")).toBe(first);
  const restarted = await expectState(await change("restart", main), "running");
  expect(restarted).toBeGreaterThan(0);
  expect(restarted).not.toBe(first);
  await expectState(await change("stop", main), "stopped");
  await expectState(await change("stop", main), "stopped");
  expect(await expectState(await change("restart", main), "running")).toBeGreaterThan(0);
  await expectState(await change("stop", main), "stopped");
});

test.if(enabled)("the JSON object has the new state of the service", async () => {
  const { code, out } = await rig.alr("--json", "service", rig.address, "start", main);
  expect(code).toBe(0);
  const answer = JSON.parse(out);
  expect(answer).toMatchObject({
    exitCode: 0, error: null, data: { name: main, state: "running", start: "manual", title: "alr test service" },
  });
  expect(answer.data.process).toBeGreaterThan(0);
  await expectState(await change("stop", main), "stopped");
});

test.if(enabled)("a Script starts, restarts and stops the service", async () => {
  const source = `const one = service(${JSON.stringify(main)});
    const all = [await one.start(), await one.restart(), await one.stop()];
    console.log(JSON.stringify(all));`;
  const { code, out, err } = await rig.alrInput(source, "script", rig.address);
  expect({ code, err }).toEqual({ code: 0, err: "" });
  const common = { name: main, start: "manual", title: "alr test service" };
  const [first, second, last] = JSON.parse(out);
  expect(first).toEqual({ ...common, state: "running", process: expect.any(Number) });
  expect(second).toEqual({ ...common, state: "running", process: expect.any(Number) });
  expect(second.process).not.toBe(first.process);
  expect(last).toEqual({ ...common, state: "stopped", process: null });
});

test.if(enabled)("a service that cannot start gives an error", async () => {
  if (windows) await system(["sc.exe", "config", main, "start=", "disabled"]);
  else await system(["systemctl", "mask", main]);
  try {
    const { code, out, err } = await change("start", main);
    expect({ code, out }).toEqual({ code: 255, out: "" });
    expect(err).toMatch(windows ? /is disabled/ : /masked/);
    const list = await rig.alr("--full", "services", rig.address);
    expect(rows(list.out).find((item) => item.name === main)).toMatchObject({ start: "disabled" });
  } finally {
    if (windows) await system(["sc.exe", "config", main, "start=", "demand"]);
    else await system(["systemctl", "unmask", main]);
  }
});

test.if(enabled && windows)("a stop names the services that need this one", async () => {
  expect((await change("start", second)).code).toBe(0);
  for (const action of ["stop", "restart"]) {
    expect(await change(action, main)).toEqual(
      { code: 255, out: "", err: "error: Other services need " + main + ". Stop them first: " + second + "\n" });
  }
  expect((await change("stop", second)).code).toBe(0);
  await expectState(await change("stop", main), "stopped");
});

test.if(enabled && !windows)("a service that fails gives the reason of systemd", async () => {
  const { code, out, err } = await change("start", second);
  expect({ code, out }).toEqual({ code: 255, out: "" });
  expect(err).toContain(second + ".service failed");
  const list = await rig.alr("--full", "services", rig.address);
  expect(rows(list.out).find((item) => item.name === second)).toMatchObject({ state: "failed" });
});

test.if(enabled && !windows)("the service of the Target Tool cannot be stopped", async () => {
  await rig.stopTarget();
  await system(["systemd-run", "--quiet", "--unit=" + target, ...rig.targetCommand]);
  try {
    let ready = await rig.alr("ping", rig.address);
    for (let tries = 0; ready.code !== 0 && tries < 50; tries++) {
      await Bun.sleep(200);
      ready = await rig.alr("ping", rig.address);
    }
    expect(ready.code).toBe(0);
    for (const action of ["stop", "restart"]) {
      const { code, err } = await change(action, target);
      expect(code).toBe(255);
      expect(err).toContain("This service is the Target Tool");
    }
    expect((await rig.alr("ping", rig.address)).code).toBe(0);
  } finally {
    await system(["systemctl", "stop", target], { check: false });
    await rig.startTarget();
  }
});
