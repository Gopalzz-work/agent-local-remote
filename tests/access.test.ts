import { afterEach, expect, test } from "bun:test";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { hostname } from "node:os";
import { join } from "node:path";
import { program, Rig, run, type Result } from "./rig";

const PASSWORD = "correct horse battery";
const NEW_PASSWORD = "another horse battery";

let rig: Rig;
let others: Record<string, string>[] = [];
afterEach(async () => {
  for (const env of others.splice(0)) await run("alr", ["stop"], env);
  await rig.stop();
});

/** Runs a program that asks for passwords. Each one is a line of stdin. */
const type = (name: string, args: string[], env: Record<string, string>, ...lines: string[]): Promise<Result> =>
  run(name, args, { ...env, ALR_TEST_PASSWORD_INPUT: "1" }, lines.map((line) => `${line}\n`).join(""));
/** The text of an error is a part of the comparison, so that a failure shows its cause. */
const good = async (result: Promise<Result>) => {
  const { code, err } = await result;
  expect({ code, err }).toEqual({ code: 0, err: "" });
};
const setPassword = () => type("alr-target", ["password", "--state", rig.target], {}, PASSWORD, PASSWORD);
const connect = (env: Record<string, string>, password = PASSWORD) => type("alr", ["connect", rig.address], env, password);

/** Another Controller on this PC, with its own key and its own Broker. It has access. */
async function otherController() {
  const env = { ALR_STATE_DIR: join(rig.root, `controller${others.length + 2}`) };
  others.push(env);
  await good(connect(env));
  const id = (await run("alr-broker", ["key"], env)).out.trim();
  return { env, id, alr: (...args: string[]) => run("alr", args, env) };
}

/** The lines of "alr controllers" as objects. */
async function controllers(env = rig.env) {
  const result = await run("alr", ["controllers", rig.address], env);
  expect(result).toMatchObject({ code: 0, err: "" });
  const [head, ...rows] = result.out.trimEnd().split("\n").map((line) => line.split("\t"));
  return rows.map((row) => Object.fromEntries(head!.map((name, i) => [name, row[i]!])));
}

const seconds = (time: string) => {
  expect(time).toMatch(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$/);
  return Date.parse(time) / 1000;
};

test("the list shows the name and the dates of each Controller", async () => {
  const start = Math.floor(Date.now() / 1000);
  rig = await Rig.start();
  await setPassword();
  const other = await otherController();
  const own = (await run("alr-broker", ["key"], rig.env)).out.trim();
  const list = await controllers();
  expect(list).toHaveLength(2);
  // Nobody knows when the first one got access, because the test wrote its key into the list.
  expect(list[0]).toMatchObject({ name: hostname(), id: own.slice(0, 16), added: "-", this_controller: "yes" });
  expect(list[1]).toMatchObject({ name: hostname(), id: other.id.slice(0, 16), this_controller: "no" });
  for (const time of [list[0]!.last_connection, list[1]!.added, list[1]!.last_connection]) {
    expect(seconds(time!)).toBeGreaterThanOrEqual(start);
    expect(seconds(time!)).toBeLessThanOrEqual(Date.now() / 1000);
  }
  expect((await controllers(other.env))[1]).toMatchObject({ id: other.id.slice(0, 16), this_controller: "yes" });
  // The information stays after a restart. A new connection changes only the date of the connection.
  await rig.alr("stop");
  await rig.stopTarget();
  await rig.startTarget();
  await Bun.sleep(1100);
  const later = await controllers();
  expect(later[1]).toEqual(list[1]!);
  expect(seconds(later[0]!.last_connection!)).toBeGreaterThan(seconds(list[0]!.last_connection!));
  const json = JSON.parse((await rig.alr("--json", "controllers", rig.address)).out);
  expect(json.exitCode).toBe(0);
  expect(json.data).toEqual({ count: 2, controllers: [
    { name: hostname(), id: own, added: null, last_connection: later[0]!.last_connection, this_controller: true },
    { name: hostname(), id: other.id, added: later[1]!.added, last_connection: later[1]!.last_connection, this_controller: false },
  ] });
});

test("a removed Controller loses its open connection and needs the Tools Password again", async () => {
  rig = await Rig.start();
  await setPassword();
  const other = await otherController();
  // A command that runs on the open connection. It would need a minute.
  const command = Bun.spawn([program("alr"), "run", rig.address, "--exec", process.execPath, "-e", "console.log('runs'); await Bun.sleep(60000)"], {
    env: { ...process.env, ...other.env }, stdin: "ignore", stdout: "pipe", stderr: "pipe" });
  const reader = command.stdout.getReader();
  expect(new TextDecoder().decode((await reader.read()).value)).toContain("runs");

  const removed = await rig.alr("controllers", rig.address, "--remove", other.id.slice(0, 16));
  expect(removed).toEqual({ code: 0, err: "", out: `The Controller ${hostname()} (${other.id.slice(0, 16)}) has no access now. A person can connect it again with the Tools Password.\n` });
  expect(await command.exited).toBe(255);
  const refused = await other.alr("ping", rig.address);
  expect(refused.code).toBe(255);
  expect(refused.err).toContain("The Target does not know the key of this Controller. Use alr connect.");
  expect((await controllers()).map((entry) => entry.this_controller)).toEqual(["yes"]);
  expect((await connect(other.env, "wrong horse battery")).code).toBe(255);
  await good(connect(other.env));
  expect(await controllers()).toHaveLength(2);
});

test("a removal needs one exact Controller, and not the own one", async () => {
  rig = await Rig.start();
  await setPassword();
  const first = await otherController();
  const second = await otherController();
  const remove = (text: string) => rig.alr("controllers", rig.address, "--remove", text);
  expect((await remove(hostname())).err).toBe("error: More than one Controller has this name. Use the id from the list.\n");
  expect((await remove(first.id.slice(0, 7))).err).toContain("The Target has no Controller with this name or id.");
  expect((await remove("nobody")).code).toBe(255);
  const own = (await run("alr-broker", ["key"], rig.env)).out.trim();
  expect((await remove(own)).err).toBe("error: This is the Controller that you use now. To remove it, use alr remove.\n");
  expect(await controllers()).toHaveLength(3);
  expect((await remove(second.id)).code).toBe(0);
  expect((await first.alr("ping", rig.address)).code).toBe(0);
});

test("a changed Tools Password works immediately, and the Controllers keep their access", async () => {
  rig = await Rig.start();
  await setPassword();
  const other = await otherController();
  expect(await type("alr", ["password", rig.address], rig.env, NEW_PASSWORD, NEW_PASSWORD)).toEqual({
    code: 0, err: "", out: `The Tools Password of ${rig.address} is changed. The Controllers keep their access.\n`,
  });
  await other.alr("stop");
  expect((await other.alr("ping", rig.address)).code).toBe(0);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  const third = { ALR_STATE_DIR: join(rig.root, "controller9") };
  others.push(third);
  expect((await connect(third)).err).toBe("error: The Tools Password is wrong.\n");
  await good(connect(third, NEW_PASSWORD));
});

test("a Tools Password that breaks a rule changes nothing, and no file has the password", async () => {
  rig = await Rig.start();
  await setPassword();
  const before = readFileSync(join(rig.target, "tools_password"), "utf8");
  const change = (...lines: string[]) => type("alr", ["password", rig.address], rig.env, ...lines);
  expect(await change("short")).toEqual({ code: 255, out: "", err: "error: The Tools Password must have 12 characters or more.\n" });
  expect((await change(NEW_PASSWORD, PASSWORD)).err).toBe("error: The two passwords are different.\n");
  expect(readFileSync(join(rig.target, "tools_password"), "utf8")).toBe(before);
  // The person can try again.
  expect((await change("short", NEW_PASSWORD, NEW_PASSWORD)).code).toBe(0);
  const after = readFileSync(join(rig.target, "tools_password"), "utf8");
  expect(after).toMatch(/^SCRAM-SHA-256\$600000:/);
  expect(after).not.toBe(before);
});

test("a Controller that removes itself changes only its own access", async () => {
  rig = await Rig.start();
  await setPassword();
  const other = await otherController();
  expect(await other.alr("remove", rig.address)).toEqual({
    code: 0, err: "", out: `This Controller has no access to ${rig.address} now. Other Controllers have access, so the Target Tool stays.\n`,
  });
  // The Controller forgets the Target too.
  expect(readFileSync(join(other.env.ALR_STATE_DIR, "trusted_targets"), "utf8")).toBe("");
  expect((await other.alr("ping", rig.address)).code).toBe(255);
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  expect(await controllers()).toHaveLength(1);
  await good(connect(other.env));
});

// A virus scanner or a backup program does this. FileShare Read: Windows refuses to replace and to delete the file.
test.if(process.platform === "win32")("a program that keeps the state files in use for a moment does not stop a change", async () => {
  rig = await Rig.start({ trust: false });
  await setPassword();
  await run("alr-target", ["key", "--state", rig.target]);
  const files = [join(rig.controller, "trusted_targets"), join(rig.controller, "known_targets"), join(rig.target, "trusted_controllers"),
    join(rig.target, "login_delay"), join(rig.target, "no_compression")];
  const holder = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", `
    $files = $env:ALR_FILES -split '\\|'; 'ready'
    while ($true) {
      $open = foreach ($file in $files) { try { [IO.File]::Open($file, 'Open', 'Read', 'Read') } catch { } }
      [Threading.Thread]::Sleep(150)
      foreach ($one in $open) { $one.Close() }
      [Threading.Thread]::Sleep(30)
    }`], { env: { ...process.env, ALR_FILES: files.join("|") }, stdin: "ignore", stdout: "pipe", stderr: "inherit" });
  try {
    await holder.stdout.getReader().read();
    for (let i = 0; i < 3; i++) {
      await good(connect(rig.env));
      for (const state of ["off", "on"]) await good(rig.alr("compression", rig.address, state));
      await good(rig.alr("remove", rig.address));
    }
  } finally {
    holder.kill();
    await holder.exited;
  }
}, 120_000);

test("the last Controller does not remove a Target Tool that the Setup Kit did not install", async () => {
  rig = await Rig.start();
  // Other lines of the list stay.
  const list = join(rig.target, "trusted_controllers");
  writeFileSync(list, `# a comment\n${readFileSync(list, "utf8")}`);
  expect(await rig.alr("--json", "remove", rig.address)).toMatchObject({ code: 0, out: expect.stringContaining("The Setup Kit did not install this Target Tool, so stop it by hand.") });
  expect(readFileSync(list, "utf8")).toBe("# a comment\n");
  expect(existsSync(join(rig.target, "identity.pem"))).toBe(true);
  expect((await rig.alr("ping", rig.address)).code).toBe(255);
});
