import { afterEach, expect, test } from "bun:test";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Gate, Rig, run } from "./rig";

const PASSWORD = "correct horse battery";

let rig: Rig;
let others: Rig[] = [];
let gates: Gate[] = [];
afterEach(async () => {
  await rig.stop();
  for (const other of others.splice(0)) await other.stop();
  for (const gate of gates.splice(0)) gate.close();
});

/** Another Target at its own port. The Controller of <rig> and this Target can know each other. */
async function otherTarget({ known }: { known: boolean }) {
  const other = await Rig.start({ trust: false });
  others.push(other);
  const controllerKey = (await run("alr-broker", ["key"], rig.env)).out;
  writeFileSync(join(other.target, "trusted_controllers"), controllerKey);
  if (known) {
    const list = join(rig.controller, "trusted_targets");
    writeFileSync(list, readFileSync(list, "utf8") + (await keyOf(other)));
  }
  return other;
}

const keyOf = async (target: Rig) => (await run("alr-target", ["key", "--state", target.target])).out;

/** Ends <rig>'s Target and starts <other> at the same address. */
async function replaceTarget(other: Rig) {
  await rig.stopTarget();
  await other.stopTarget();
  other.port = rig.port;
  await other.startTarget();
}

/** The second address of a Target. */
function newAddress(target: Rig) {
  const gate = new Gate(target.port);
  gates.push(gate);
  return gate.address;
}

const name = async (target: string, text: string) => expect((await rig.alr("name", target, text)).err).toBe("");
const marker = (file: string) => ["--exec", process.execPath, "-e", `require("fs").writeFileSync(${JSON.stringify(file)}, "")`];

/** Types passwords into a program, one in each line. */
async function type(tool: string, args: string[], env: Record<string, string>, ...lines: string[]) {
  return run(tool, args, { ...env, ALR_TEST_PASSWORD_INPUT: "1" }, lines.map((line) => `${line}\n`).join(""));
}

for (const known of [false, true]) {
  test(`a different PC at a known address stops the work, and the Controller knows it: ${known}`, async () => {
    rig = await Rig.start();
    const other = await otherTarget({ known });
    const file = join(rig.root, "ran");
    expect((await rig.alr("run", rig.address, ...marker(file))).code).toBe(0);
    expect(await Bun.file(file).exists()).toBe(true);
    await name(rig.address, "pc1");
    await replaceTarget(other);

    const wrong = join(rig.root, "wrong");
    for (const target of [rig.address, "pc1"]) {
      const result = await rig.alr("run", target, ...marker(wrong));
      expect(result.code).toBe(255);
      expect(result.out).toBe("");
      expect(result.err).toBe(`error: ${rig.address}: A different PC answers at the address of the Target pc1. The operation did not start. If pc1 has a new address, use that address. If the different PC is correct, use alr connect with this address.\n`);
    }
    // A new Broker knows it too.
    await rig.alr("stop");
    expect((await rig.alr("run", rig.address, ...marker(wrong))).err).toContain("A different PC answers");
    expect(await Bun.file(wrong).exists()).toBe(false);
  }, 60_000);
}

test("another way to write a known address does not hide a different PC", async () => {
  rig = await Rig.start();
  const other = await otherTarget({ known: true });
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  await replaceTarget(other);
  const result = await rig.alr("ping", `[::ffff:127.0.0.1]:${rig.port}`);
  expect(result.err).toContain("A different PC answers");
});

test("a known Target at a new address needs no setup, and its name uses the new address", async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  await name(rig.address, "pc1");
  const address = newAddress(rig);
  expect((await rig.alr("ping", address)).code).toBe(0);
  const result = await rig.alr("targets");
  expect(result).toEqual({ code: 0, err: "", out: `pc1\t${address}\t${(await keyOf(rig)).slice(0, 16)}\n` });
  expect((await rig.alr("ping", "pc1")).code).toBe(0);
  expect(gates[0]!.connections).toBe(1);
});

test("a person can give, change and list names", async () => {
  rig = await Rig.start();
  const other = await otherTarget({ known: true });
  expect(await rig.alr("targets")).toEqual({ code: 0, out: "No Target is known. Use alr connect.\n", err: "" });
  await rig.alr("ping", rig.address);
  await rig.alr("ping", other.address);
  const first = `${rig.address}\t${(await keyOf(rig)).slice(0, 16)}`;
  const second = `${other.address}\t${(await keyOf(other)).slice(0, 16)}`;
  const list = async () => (await rig.alr("targets")).out.trim().split("\n").sort();
  expect(await list()).toEqual([`-\t${first}`, `-\t${second}`].sort());

  expect(await rig.alr("name", rig.address, "pc1")).toEqual({ code: 0, out: `The Target ${rig.address} has the name pc1.\n`, err: "" });
  await name(other.address, "Pi-5.lab");
  expect(await list()).toEqual([`Pi-5.lab\t${second}`, `pc1\t${first}`]);

  await name("pc1", "build_pc");
  expect(await list()).toEqual([`Pi-5.lab\t${second}`, `build_pc\t${first}`]);
  expect((await rig.alr("ping", "BUILD_PC")).code).toBe(0);
  expect(await rig.alr("ping", "pc1")).toEqual({ code: 255, out: "", err: "error: No Target has this name. Use alr targets to see the names.\n" });

  expect(await rig.alr("name", other.address, "Build_PC")).toEqual({
    code: 255, out: "", err: "error: Another Target has this name. Give that Target a new name first.\n",
  });
  expect(await list()).toEqual([`Pi-5.lab\t${second}`, `build_pc\t${first}`]);
});

test("a wrong name or an unknown Target gives a clear error", async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  for (const text of ["", "5pc", "my pc", "pc:1", "pc/1", "-pc", "p\u00e4", "x".repeat(33)]) {
    expect(await rig.alr("name", rig.address, text)).toEqual({
      code: 255, out: "", err: "error: A name starts with an English letter. It has 32 characters at most: letters, digits, \".\", \"-\" and \"_\".\n",
    });
  }
  await name(rig.address, "x".repeat(32));
  expect((await rig.alr("name", "127.0.0.1:1", "pc1")).err).toBe("error: The Controller does not know this Target. Use alr connect.\n");
  expect((await rig.alr("name", rig.address)).err).toBe("usage: alr name <target> <name>\n");
});

test("each command accepts a name", async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  await name(rig.address, "pc1");
  await rig.alr("stop");
  expect((await rig.alr("ping", "pc1")).out).toMatch(/^pc1 answered in \d+ ms\n$/);
  expect((await rig.alr("run", "pc1", "echo hello")).out.trim()).toBe("hello");
  const path = join(rig.root, "text.txt");
  const written = /version (\w+)/.exec((await rig.alrInput("one\n", "write", "pc1", path)).out)?.[1];
  expect((await rig.alr("read", "pc1", path)).out).toBe("one\n");
  expect((await rig.alr("edit", "pc1", path, "--version", written!, "--old", "one", "--new", "two")).code).toBe(0);
  expect(readFileSync(path, "utf8")).toBe("two\n");
  expect((await rig.alr("list", "pc1", rig.root)).out).toContain("text.txt");
  expect((await rig.alr("pull", "pc1", path, join(rig.root, "copy.txt"))).code).toBe(0);
  expect(readFileSync(join(rig.root, "copy.txt"), "utf8")).toBe("two\n");
  expect((await rig.alr("compression", "pc1")).out).toBe("Compression is on for new connections.\n");
  expect(await rig.alr("job", "list", "pc1")).toEqual({ code: 0, out: "", err: "note: The Target has no Jobs.\n" });
  expect(await rig.alr("connect", "pc1")).toEqual({ code: 0, out: "This Controller already has access to pc1.\n", err: "" });
});

test("a name and its address use the same connection", async () => {
  rig = await Rig.start();
  const address = newAddress(rig);
  await rig.alr("ping", address);
  await name(address, "pc1");
  await rig.alr("ping", "pc1");
  expect(gates[0]!.connections).toBe(1);
});

test("a login accepts a different PC at a known address, and then it can get the name", async () => {
  rig = await Rig.start();
  const other = await otherTarget({ known: false });
  await rig.alr("ping", rig.address);
  await name(rig.address, "pc1");
  await replaceTarget(other);
  await type("alr-target", ["password", "--state", other.target], {}, PASSWORD, PASSWORD);

  // The name still means the old PC, so it cannot start a login on the different one.
  for (const [tool, command] of [["alr", "connect"], ["alr-broker", "login"]] as const) {
    const result = await type(tool, [command, "pc1"], rig.env, PASSWORD);
    expect(result.code).toBe(255);
    expect(result.err).toContain("A different PC answers");
  }
  // The address alone gives no warning, so it cannot start a login on the different PC. The last text proves that
  // the password was not used.
  const log = async (command: string, password: string) => type("alr-broker", [command, rig.address], rig.env, password);
  const refused = await log("login", PASSWORD);
  expect(refused.code).toBe(255);
  expect(refused.err).toStartWith("error: A different PC answers at this address. It got no login.");
  expect((await log("login-window", PASSWORD)).err).toBe(refused.err);
  expect((await log("login-different", "wrong horse battery")).err).toBe("error: The Tools Password is wrong.\n");
  expect((await rig.alr("targets")).out).toBe(`pc1\t${rig.address}\t${(await keyOf(rig)).slice(0, 16)}\n`);
  expect((await type("alr", ["connect", rig.address], rig.env, "wrong horse battery")).code).toBe(255);
  expect((await rig.alr("ping", rig.address)).err).toContain("A different PC answers");

  expect((await type("alr", ["connect", rig.address], rig.env, PASSWORD)).err).toBe("");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect((await rig.alr("ping", "pc1")).err).toBe("error: The address of this Target is not known now. Use its new IP address.\n");
  await name(rig.address, "pc1");
  expect((await rig.alr("targets")).out).toBe(`pc1\t${rig.address}\t${(await keyOf(other)).slice(0, 16)}\n`);
  expect((await rig.alr("ping", "pc1")).code).toBe(0);
});

test("a login after a lost list saves the address, so that the Target can get a name", async () => {
  rig = await Rig.start({ trust: false });
  await type("alr-target", ["password", "--state", rig.target], {}, PASSWORD, PASSWORD);
  // alr-broker login does not use the Broker.
  expect((await type("alr-broker", ["login", rig.address], rig.env, PASSWORD)).code).toBe(0);
  await name(rig.address, "pc1");
  expect((await rig.alr("ping", "pc1")).code).toBe(0);
});

test("the JSON output has the name, the address, the key and each error", async () => {
  rig = await Rig.start();
  const other = await otherTarget({ known: false });
  const json = async (...args: string[]) => {
    const result = await rig.alr("--json", ...args);
    expect(result.err).toBe("");
    return JSON.parse(result.out);
  };
  expect(await json("targets")).toMatchObject({ exitCode: 0, error: null, data: { count: 0, targets: [] } });
  await rig.alr("ping", rig.address);
  const key = (await keyOf(rig)).trim();
  expect(await json("name", rig.address, "pc1")).toMatchObject({
    exitCode: 0, error: null, data: { name: "pc1", address: rig.address, key },
  });
  expect(await json("targets")).toMatchObject({
    exitCode: 0, data: { count: 1, targets: [{ name: "pc1", address: rig.address, key }] }, stdout: `pc1\t${rig.address}\t${key.slice(0, 16)}\n`,
  });
  expect(await json("name", "pc2", "pc3")).toMatchObject({ exitCode: 255, error: expect.stringMatching(/^No Target has this name/) });
  expect(await json("run", "pc1", "echo hello")).toMatchObject({ exitCode: 0, error: null });
  await replaceTarget(other);
  expect(await json("run", "pc1", "echo hello")).toMatchObject({
    exitCode: 255, stdout: "", error: expect.stringContaining("A different PC answers at the address of the Target pc1."),
  });
});

test("alr remove accepts a name, and the Controller forgets the name and the address", async () => {
  rig = await Rig.start();
  const other = await otherTarget({ known: true });
  await rig.alr("ping", rig.address);
  await rig.alr("ping", newAddress(rig));
  await name(rig.address, "pc1");
  await rig.alr("ping", other.address);
  await name(other.address, "pc2");
  const result = await rig.alr("remove", "pc1");
  expect(result.err).toBe("");
  expect(result.out).toStartWith("This Controller has no access to pc1 now.");
  expect((await rig.alr("targets")).out).toBe(`pc2\t${other.address}\t${(await keyOf(other)).slice(0, 16)}\n`);
  expect((await rig.alr("ping", "pc1")).err).toContain("No Target has this name.");
  expect((await rig.alr("remove", "pc1")).err).toContain("No Target has this name.");
  // The address is free for another Target.
  await replaceTarget(other);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
});

test("a damaged list of known Targets stops the work", async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  await rig.alr("stop");
  writeFileSync(join(rig.controller, "known_targets"), "address 1234\n");
  for (const args of [["ping", rig.address], ["targets"], ["name", rig.address, "pc1"]]) {
    expect(await rig.alr(...args)).toEqual({
      code: 255, out: "", err: "error: The file known_targets in the state folder has an error or cannot be used.\n",
    });
  }
});
