import { afterEach, beforeEach, expect, test } from "bun:test";
import { arch, cpus, hostname, networkInterfaces, totalmem, uptime, userInfo } from "node:os";
import { Client, hello, open, result, Type } from "./broker_client";
import { Rig } from "./rig";

const windows = process.platform === "win32";
const systemd = !windows && (await Bun.file("/run/systemd/system").stat().catch(() => null)) !== null;

let rig: Rig;
const children: Bun.Subprocess[] = [];
beforeEach(async () => {
  rig = await Rig.start();
});
afterEach(async () => {
  for (const child of children.splice(0)) {
    child.kill("SIGKILL");
    await child.exited;
  }
  await rig.stop();
});

/** A process of this test. It ignores SIGTERM if <stubborn>. */
async function startChild(stubborn = false) {
  const script = (stubborn ? "process.on('SIGTERM', () => {});" : "") + "console.log('ready'); setInterval(() => {}, 1000)";
  const child = Bun.spawn([process.execPath, "-e", script, "alr-marker-\u03a9"], {
    stdin: "ignore", stdout: "pipe", stderr: "inherit",
  });
  children.push(child);
  await child.stdout.getReader().read();
  return child;
}

type Row = Record<string, string>;
/** Each table has a line with the names of its fields. An empty line is between two tables. */
function tables(text: string): Row[][] {
  expect(text.endsWith("\n")).toBe(true);
  return text.slice(0, -1).split("\n\n").map((part) => {
    const [head, ...lines] = part.split("\n").map((line) => line.split("\t"));
    for (const line of lines) expect(line.length).toBe(head!.length);
    return lines.map((line) => Object.fromEntries(line.map((value, i) => [head![i]!, value])));
  });
}

async function table(...args: string[]) {
  const [command, ...rest] = args;
  // Without --full, a long list is cut.
  const result = await rig.alr("--full", command!, rig.address, ...rest);
  expect({ code: result.code, err: result.err }).toEqual({ code: 0, err: "" });
  return tables(result.out);
}

// System data

test("info gives the system, processor, memory, disks and addresses", async () => {
  const [facts, disks, addresses] = await table("info");
  const values = Object.fromEntries(facts!.map((row) => [row.name!, row.value!]));
  expect(Object.keys(values)).toEqual([
    "host", "system", "version", "architecture", "processor", "processors",
    "memory_bytes", "memory_free_bytes", "uptime_seconds",
  ]);
  expect(values.host!.toLowerCase()).toBe(hostname().toLowerCase());
  expect(values.system).toBe(windows ? "windows" : "linux");
  expect(values.version).toMatch(windows ? /^Windows .*\d+\.\d+\.\d+/ : /kernel \d+\./);
  expect(values.architecture).toBe(arch());
  expect(values.processor!.length).toBeGreaterThan(1);
  expect(Number(values.processors)).toBe(cpus().length);
  expect(Math.abs(Number(values.memory_bytes) / totalmem() - 1)).toBeLessThan(0.01);
  expect(Number(values.memory_free_bytes)).toBeGreaterThan(0);
  expect(Number(values.memory_free_bytes)).toBeLessThan(Number(values.memory_bytes));
  expect(Math.abs(Number(values.uptime_seconds) - uptime())).toBeLessThan(120);

  const root = disks!.find((disk) => disk.path === (windows ? process.env.SystemDrive + "\\" : "/"))!;
  expect(Object.keys(root)).toEqual(["path", "type", "size_bytes", "free_bytes"]);
  expect(Number(root.size_bytes)).toBeGreaterThan(1_000_000);
  expect(Number(root.free_bytes)).toBeLessThanOrEqual(Number(root.size_bytes));

  const expected = Object.values(networkInterfaces()).flatMap((list) => list!)
    .filter((item) => !item.internal && !item.address.startsWith("fe80")).map((item) => item.cidr!);
  const found = addresses!.map((row) => row.address!);
  // Privacy addresses can change between the two reads, so the test compares only IPv4.
  // Bun does not show the address of a network that is down, for example of Docker. alr shows it.
  const v4 = (list: string[]) => list.filter((address) => address.includes("."));
  expect(v4(found)).toEqual(expect.arrayContaining(v4(expected)));
});

// Processes

test("ps shows a process of this test, and kill stops it", async () => {
  const child = await startChild();
  const [list] = await table("ps");
  const row = list!.find((item) => item.id === String(child.pid))!;
  expect(Object.keys(row)).toEqual(["id", "parent", "user", "memory_bytes", "cpu_seconds", "name", "command"]);
  expect(row.parent).toBe(String(process.pid));
  expect(row.user!.toLowerCase()).toEndWith(userInfo().username.toLowerCase());
  expect(Number(row.memory_bytes)).toBeGreaterThan(1_000_000);
  expect(row.cpu_seconds).toMatch(/^\d+$/);
  expect(row.name).toStartWith("bun");
  expect(row.command).toContain("alr-marker-\u03a9");

  const stopped = await rig.alr("kill", rig.address, String(child.pid));
  expect(stopped).toEqual({ code: 0, out: "stopped process " + child.pid + " (" + row.name + ")\n", err: "" });
  await child.exited;
  const [after] = await table("ps");
  expect(after!.some((item) => item.id === String(child.pid))).toBe(false);
});

test.if(!windows)("kill stops a process that ignores the polite signal", async () => {
  const child = await startChild(true);
  expect((await rig.alr("kill", rig.address, String(child.pid))).code).toBe(0);
  await child.exited;
  expect(child.signalCode).toBe("SIGKILL");
});

test("kill gives a clear error", async () => {
  const child = await startChild();
  child.kill("SIGKILL");
  await child.exited;
  expect(await rig.alr("kill", rig.address, String(child.pid)))
    .toEqual({ code: 255, out: "", err: "error: No process has the number " + child.pid + ".\n" });
  for (const wrong of ["0", "-1", "x", "4294967295"]) {
    expect((await rig.alr("kill", rig.address, wrong)).err).toStartWith("usage: ");
  }
});

test("kill does not stop the first process of the system", async () => {
  // This is safe with each right: Windows and Linux always refuse it, and alr sends no signal.
  const { code, err } = await rig.alr("kill", rig.address, windows ? "4" : "1");
  expect(code).toBe(255);
  const refused = !windows && process.getuid!() === 0 ? /cannot be stopped/ : /^error: The permission to stop process \d+ is missing/;
  expect(err).toMatch(refused);
});

test("kill does not stop the Target Tool", async () => {
  const { code, err } = await rig.alr("kill", rig.address, String(rig.targetProcess));
  expect(code).toBe(255);
  expect(err).toContain("is the Target Tool");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});

// Services

test.if(windows || systemd)("services shows the services of the Target", async () => {
  const [list] = await table("services");
  const known = windows ? "RpcSs" : "systemd-journald";
  const row = list!.find((item) => item.name === known)!;
  expect(Object.keys(row)).toEqual(["name", "state", "start", "process", "title"]);
  expect(row.state).toBe("running");
  expect(Number(row.process)).toBeGreaterThan(0);
  expect(row.title!.length).toBeGreaterThan(5);
  for (const item of list!) {
    expect(item.state).toMatch(/^(running|finished|stopped|starting|stopping|paused|failed)$/);
    expect(item.start).toMatch(/^(automatic|manual|disabled|-)$/);
  }
  expect(new Set(list!.map((item) => item.name)).size).toBe(list!.length);
  expect(list!.some((item) => item.state !== "running")).toBe(true);
});

test.if(!windows && !systemd)("a Linux Target without systemd gives a clear error", async () => {
  for (const args of [["services", rig.address], ["service", rig.address, "start", "x"]]) {
    const { code, err } = await rig.alr(...args);
    expect(code).toBe(255);
    expect(err).toContain("systemd");
  }
});

test.if(windows || systemd)("service gives a clear error for a wrong name", async () => {
  for (const action of ["start", "stop", "restart"]) {
    expect(await rig.alr("service", rig.address, action, "alr-no-such-service"))
      .toEqual({ code: 255, out: "", err: "error: There is no service with the name alr-no-such-service.\n" });
  }
  for (const args of [["start"], ["pause", "x"], ["start", ""], ["start", "x", "y"], ["start", "x".repeat(300)]]) {
    expect((await rig.alr("service", rig.address, ...args)).err).toStartWith("usage: ");
  }
  if (!windows) {
    for (const name of ["*", "--force", "a b"]) {
      expect((await rig.alr("service", rig.address, "stop", name)).err).toContain("is not correct");
    }
  }
});

/** True if this account can change services. */
async function administrator() {
  if (!windows) return process.getuid!() === 0;
  return (await Bun.spawn(["net.exe", "session"], { stdin: "ignore", stdout: "ignore", stderr: "ignore" }).exited) === 0;
}

test.if((windows || systemd) && !(await administrator()))("service gives a clear error when the right is missing", async () => {
  // This service always runs. So a start changes nothing, also if the system permits it.
  const { code, err } = await rig.alr("service", rig.address, "start", windows ? "RpcSs" : "systemd-journald");
  expect(code).toBe(255);
  expect(err).toMatch(/^error: The permission to start the service (RpcSs|systemd-journald) is missing/);
});

// JSON

async function json(...args: string[]) {
  const { code, out, err } = await rig.alr("--json", ...args);
  expect(err).toBe("");
  const answer = JSON.parse(out);
  expect(answer.exitCode).toBe(code);
  return answer;
}

test("the JSON object has the values of info and kill", async () => {
  const info = await json("info", rig.address);
  expect(info.error).toBeNull();
  expect(info.data).toMatchObject({
    system: windows ? "windows" : "linux", architecture: arch(), processors: cpus().length,
  });
  expect(Object.keys(info.data).length).toBe(9);
  expect(info.data.memory_bytes).toBeGreaterThan(1_000_000);
  expect(tables(info.stdout).length).toBe(3);

  const child = await startChild();
  const kill = await json("kill", rig.address, String(child.pid));
  expect(kill).toMatchObject({ exitCode: 0, error: null, data: { process: child.pid } });
  await child.exited;
  expect(await json("kill", rig.address, String(child.pid)))
    .toMatchObject({ exitCode: 255, error: "No process has the number " + child.pid + ".", data: {}, stdout: "" });
});

test("the JSON object has each process as an object, and the text table too", async () => {
  const answer = await json("ps", rig.address);
  expect({ code: answer.exitCode, error: answer.error, names: Object.keys(answer.data) }).toEqual({ code: 0, error: null, names: ["processes"] });
  const own = answer.data.processes.find((row: { id: number }) => row.id === process.pid);
  expect(own).toEqual({
    id: process.pid, parent: process.ppid, user: expect.any(String), memory_bytes: expect.any(Number), cpu_seconds: expect.any(Number),
    name: expect.stringMatching(/^bun/), command: expect.any(String),
  });
  const text = answer.stdoutCut ? await Bun.file(answer.stdoutFile).text() : answer.stdout;
  expect(tables(text)[0]!.some((row) => row.id === String(process.pid))).toBe(true);
});

test.if(windows || systemd)("the JSON object has the services and the error of a service", async () => {
  const list = await json("services", rig.address);
  const text = list.stdoutCut ? await Bun.file(list.stdoutFile).text() : list.stdout;
  const rows = tables(text)[0]!;
  expect(rows.length).toBeGreaterThan(5);
  const value = (name: string, text: string) => text === "-" ? null : name === "process" ? Number(text) : text;
  expect(list.data).toEqual({ services: rows.map((row) => Object.fromEntries(Object.entries(row).map(([name, text]) => [name, value(name, text)]))) });
  expect(await json("service", rig.address, "start", "alr-no-such-service")).toMatchObject({
    exitCode: 255, error: "There is no service with the name alr-no-such-service.", data: {},
  });
});

// Names

test("the commands accept the name of a Target", async () => {
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect((await rig.alr("name", rig.address, "test-pc")).code).toBe(0);
  expect((await json("info", "test-pc")).data.system).toBe(windows ? "windows" : "linux");
  const child = await startChild();
  expect(await json("kill", "test-pc", String(child.pid))).toMatchObject({ exitCode: 0, data: { process: child.pid } });
  await child.exited;
  expect((await rig.alr("ps", "other-pc")).code).toBe(255);
});

// Packets

test("wrong arguments in a packet are refused", async () => {
  await rig.alr("ping", rig.address);
  const client = await Client.connect(rig.endpoint);
  client.send(hello());
  try {
    const wrong: [number, number[]][] = [
      [60, [0]], [61, [0]], [63, [0]], [62, []], [62, [0, 0, 0]], [62, [0, 0, 0, 0]], [62, [255, 0, 0, 1]],
      [64, []], [64, [1]], [64, [0, 65]], [64, [4, 65]], [64, [1, 65, 0, 66]], [64, [1, ...Array(300).fill(65)]],
    ];
    let stream = 0;
    for (const [operation, bytes] of wrong) {
      client.send(open(++stream, operation, rig.address, new Uint8Array(bytes)));
      const answer = await client.next((packet) => packet.type === Type.result && packet.stream === stream);
      expect({ operation, bytes, ...result(answer!) })
        .toEqual({ operation, bytes, status: 2, code: 0, text: "The arguments of the request are wrong." });
    }
  } finally {
    client.close();
  }
});
