import { afterEach, expect, test } from "bun:test";
import { existsSync, readdirSync, readFileSync, rmSync, statSync } from "node:fs";
import { networkInterfaces } from "node:os";
import { basename, dirname, join } from "node:path";
import { program, Rig, run, withoutAlias, type Result } from "./rig";

const windows = process.platform === "win32";
const PASSWORD = "correct horse battery";
const WRONG = "wrong horse battery";
const input = { ALR_TEST_PASSWORD_INPUT: "1" };

let rig: Rig;
let others: Record<string, string>[] = [];
afterEach(async () => {
  for (const env of others.splice(0)) await run("alr", ["stop"], env);
  await rig.stop();
});

/** Runs a program that asks for passwords. Each one is a line of stdin. */
async function type(name: string, args: string[], env: Record<string, string>, ...lines: string[]): Promise<Result> {
  const child = Bun.spawn([program(name), ...args], {
    env: { ...process.env, ...env, ...input }, stdin: new Blob(lines.map((line) => `${line}\n`)),
    stdout: "pipe", stderr: "pipe", timeout: 60_000,
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  return { code, out, err };
}

const setPassword = (password: string, again = password) =>
  type("alr-target", ["password", "--state", rig.target], {}, password, again);
const connect = (password: string, env = rig.env, address = rig.address) =>
  type("alr", ["connect", address], env, password);

/** Another Controller on this PC, with its own key and its own Broker. */
function otherController() {
  const env = { ALR_STATE_DIR: join(rig.root, `controller${others.length + 2}`) };
  others.push(env);
  return env;
}

const trusted = (folder: string, list: string) =>
  existsSync(join(folder, list)) ? readFileSync(join(folder, list), "utf8") : "";

test("a new Controller has access after one login, and needs no password later", async () => {
  rig = await Rig.start({ trust: false });
  expect(await setPassword(PASSWORD)).toEqual({ code: 0, out: "The Tools Password is set.\n", err: "" });
  expect(await connect(PASSWORD)).toEqual({ code: 0, out: `This Controller has access to ${rig.address}.\n`, err: "" });
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  await rig.alr("stop");
  await rig.stopTarget();
  await rig.startTarget();
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  // No password is available here, so this proves that nothing asks for it.
  expect(await rig.alr("connect", rig.address)).toEqual({
    code: 0, out: `This Controller already has access to ${rig.address}.\n`, err: "",
  });
});

test("the password is in no file of the Controller and the Target", async () => {
  rig = await Rig.start({ trust: false });
  await setPassword(PASSWORD);
  await connect(PASSWORD);
  const forms = [PASSWORD, btoa(PASSWORD).replace(/=+$/, ""), Buffer.from(PASSWORD).toString("hex")];
  for (const folder of [rig.controller, rig.target]) {
    for (const name of readdirSync(folder)) {
      const path = join(folder, name);
      if (!statSync(path).isFile() || name.endsWith(".lock")) continue;
      const text = readFileSync(path, "latin1");
      for (const form of forms) expect(text).not.toContain(form);
    }
  }
  expect(readFileSync(join(rig.target, "tools_password"), "utf8")).toMatch(/^SCRAM-SHA-256\$600000:[^$]+\$[^:]+:\S+\n$/);
});

test("only this user account can read the secret files", async () => {
  rig = await Rig.start({ trust: false });
  await setPassword(PASSWORD);
  for (const path of [join(rig.controller, "identity.pem"), join(rig.target, "identity.pem"), join(rig.target, "tools_password")]) {
    if (!windows) {
      expect(statSync(path).mode & 0o777).toBe(0o600);
      continue;
    }
    const child = Bun.spawn(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
      "[IO.File]::GetAccessControl($env:ALR_FILE).GetSecurityDescriptorSddlForm('Access'); [Security.Principal.WindowsIdentity]::GetCurrent().User.Value"],
      { env: { ...process.env, ALR_FILE: path }, stdin: "ignore", stdout: "pipe", stderr: "inherit" });
    const [rights, user] = (await new Response(child.stdout).text()).trim().split(/\r?\n/);
    expect(withoutAlias(rights!, user!)).toBe(`D:P(A;;FA;;;${user})`);
  }
});

test("a wrong password gives no access, and the person can try again", async () => {
  rig = await Rig.start({ trust: false });
  await setPassword(PASSWORD);
  expect(await connect(WRONG)).toEqual({ code: 255, out: "", err: "error: The Tools Password is wrong.\n" });
  expect(trusted(rig.target, "trusted_controllers")).toBe("");
  expect(trusted(rig.controller, "trusted_targets")).toBe("");
  expect((await rig.alr("ping", rig.address)).code).toBe(255);
  const json = await type("alr", ["--json", "connect", rig.address], rig.env, WRONG);
  expect(json.err).toBe("error: The Tools Password is wrong.\n");
  expect(JSON.parse(json.out)).toMatchObject({ exitCode: 255, error: expect.any(String) });
  const second = await type("alr", ["connect", rig.address], rig.env, WRONG, PASSWORD);
  expect(second.code).toBe(0);
});

test("a Controller that lost the key of the Target can log in again", async () => {
  rig = await Rig.start();
  await setPassword(PASSWORD);
  rmSync(join(rig.controller, "trusted_targets"));
  expect((await connect(PASSWORD)).code).toBe(0);
  expect(trusted(rig.target, "trusted_controllers").trim().split("\n").length).toBe(1);
});

test("a program of a release accepts a password only from a person at a terminal", async () => {
  rig = await Rig.start({ trust: false });
  await setPassword(PASSWORD);
  const before = readFileSync(join(rig.target, "tools_password"), "utf8");
  const release = (name: string) => join(dirname(program(name)), "versions", "release", basename(program(name)));
  for (const [name, args] of [["alr-target", ["password", "--state", rig.target]], ["alr-broker", ["login", rig.address]]] as const) {
    // A separate process has no terminal, also if a person starts this test in one.
    const child = Bun.spawn([release(name), ...args], {
      detached: true, env: { ...process.env, ...rig.env, ...input }, stdin: new Blob([`${PASSWORD}\n${PASSWORD}\n`]),
      stdout: "pipe", stderr: "pipe", timeout: 20_000,
    });
    expect([name, await new Response(child.stderr).text(), await child.exited]).toEqual([name, "error: A person must run this command in a terminal.\n", 255]);
  }
  expect(readFileSync(join(rig.target, "tools_password"), "utf8")).toBe(before);
  expect(trusted(rig.controller, "trusted_targets")).toBe("");
  // "alr" would open a window here.
  for (const name of ["alr", "alr-broker", "alr-target"]) {
    expect(readFileSync(program(name), "latin1")).toContain("ALR_TEST_PASSWORD_INPUT");
    expect(readFileSync(release(name), "latin1")).not.toContain("ALR_TEST_PASSWORD_INPUT");
  }
});

test("a Tools Password that breaks a rule is refused when it is set", async () => {
  rig = await Rig.start({ trust: false });
  const cases: [string, string, string][] = [
    ["elevenchars", "elevenchars", "The Tools Password must have 12 characters or more."],
    ["x".repeat(129), "x".repeat(129), "The Tools Password is too long."],
    ["pässword password", "pässword password", "The Tools Password can have only English letters, digits, spaces and the signs of a US keyboard."],
    [PASSWORD, WRONG, "The two passwords are different."],
  ];
  for (const [first, second, problem] of cases) {
    expect(await setPassword(first, second)).toEqual({ code: 255, out: "", err: `error: ${problem}\n` });
  }
  expect(existsSync(join(rig.target, "tools_password"))).toBe(false);
  expect(await connect(PASSWORD)).toEqual({
    code: 255, out: "", err: "error: The Target has no Tools Password. Set it on the Target first.\n",
  });
  expect((await setPassword("twelve chars")).code).toBe(0);
  expect((await connect("twelve chars")).code).toBe(0);
});

test("a new Tools Password works immediately, and old Controllers keep their access", async () => {
  rig = await Rig.start({ trust: false });
  await setPassword(PASSWORD);
  await connect(PASSWORD);
  await setPassword("another password");
  await rig.alr("stop");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  const other = otherController();
  expect((await connect(PASSWORD, other)).err).toBe("error: The Tools Password is wrong.\n");
  expect((await connect("another password", other)).code).toBe(0);
});

const waitTime = (result: Result) => Number(/new Controllers for (\d+) seconds/.exec(result.err)?.[1]);

test("5 wrong passwords stop new Controllers for 1 minute and then longer, but not the known ones", async () => {
  rig = await Rig.start();
  await setPassword(PASSWORD);
  const other = otherController();
  const guess = async () => {
    for (let i = 0; i < 5; i++) expect((await connect(WRONG, other)).err).toBe("error: The Tools Password is wrong.\n");
  };
  await guess();
  // More tries, also with the correct password, do not change the end of the delay.
  const first = waitTime(await connect(PASSWORD, other));
  expect(first).toBeGreaterThan(50);
  expect(first).toBeLessThanOrEqual(60);
  await Bun.sleep(3000);
  expect(waitTime(await connect(WRONG, other))).toBeLessThanOrEqual(first - 3);

  // The known Controller works on its connection and on a new one.
  expect((await rig.alr("ping", rig.address)).code).toBe(0);
  await rig.alr("stop");
  expect((await rig.alr("ping", rig.address)).code).toBe(0);

  // A restart does not make the delay shorter.
  await rig.stopTarget();
  await rig.startTarget();
  const restarted = waitTime(await connect(PASSWORD, other));
  expect(restarted).toBeGreaterThan(50);
  await Bun.sleep((restarted + 1) * 1000);
  await guess();
  const longer = waitTime(await connect(PASSWORD, other));
  expect(longer).toBeGreaterThan(110);
  expect(longer).toBeLessThanOrEqual(120);

  // The person at the Target can end the delay with a new password.
  await setPassword(PASSWORD);
  expect((await connect(PASSWORD, other)).code).toBe(0);
}, 180_000);

test("a terminal does not show the password, and stdin and stdout never have it", async () => {
  rig = await Rig.start({ trust: false });
  let screen = "";
  const answers = [PASSWORD, PASSWORD];
  const child = Bun.spawn([program("alr-target"), "password", "--state", rig.target], {
    terminal: {
      cols: 120, rows: 30,
      data(terminal, bytes) {
        screen += new TextDecoder().decode(bytes);
        if (answers.length > 0 && screen.includes(answers.length === 2 ? "or more):" : "password again:")) terminal.write(`${answers.shift()}\r`);
      },
    },
  });
  expect(await child.exited).toBe(0);
  await Bun.sleep(200);
  child.terminal?.close();
  expect(screen).toContain("New Tools Password (12 characters or more):");
  expect(screen).toContain("The Tools Password is set.");
  expect(screen).not.toContain("horse");
  expect((await connect(PASSWORD)).code).toBe(0);
});

/** Runs false_target and returns what it received. */
async function falseTarget(iterations: string) {
  rig = await Rig.start({ trust: false });
  const child = Bun.spawn([program("false_target"), join(rig.root, "false"), iterations], { stdin: "ignore", stdout: "pipe", stderr: "inherit" });
  let text = "";
  const reading = (async () => {
    for await (const part of child.stdout) text += new TextDecoder().decode(part);
  })();
  while (!text.includes("\n")) await Bun.sleep(20);
  const result = await connect(PASSWORD, rig.env, `127.0.0.1:${parseInt(text)}`);
  child.kill();
  await reading;
  return { result, received: text.trim().split(/\r?\n/).slice(1) };
}

test("a Target that does not know the password is refused, and it never sees the password", async () => {
  const { result, received } = await falseTarget("600000");
  expect(result.err).toBe("error: The Target does not know the Tools Password. It is possibly a false Target. The Controller did not save its key.\n");
  expect(result.code).toBe(255);
  expect(trusted(rig.controller, "trusted_targets")).toBe("");
  expect(received).toHaveLength(2);
  expect(received[0]).toMatch(/^p=tls-exporter,,n=alr,r=[^,]{32}$/);
  expect(received[1]).toMatch(/^c=cD10bHMtZXhwb3J0ZXIsL[^,]+,r=[^,]+,p=[^,]{44}$/);
});

test("a Target that asks for a weak calculation gets no answer", async () => {
  const { result, received } = await falseTarget("4096");
  expect(result.err).toBe("error: The Target asked for an unsafe login. It is possibly a false Target.\n");
  expect(received).toHaveLength(1);
});

test("connections with no login do not block a Controller, and they end soon", async () => {
  rig = await Rig.start();
  await setPassword(PASSWORD);
  await rig.alr("ping", rig.address);
  let closed = 0;
  const start = Date.now();
  const silent = await Promise.all(Array.from({ length: 60 }, () => Bun.connect({
    hostname: "127.0.0.1", port: rig.port, socket: { data() {}, error() {}, close: () => void closed++ },
  })));
  expect((await rig.alr("ping", rig.address)).code).toBe(0); // the open connection
  await rig.alr("stop");
  expect((await rig.alr("ping", rig.address)).code).toBe(0); // a new connection
  expect((await connect(PASSWORD, otherController())).code).toBe(0);
  while (closed < silent.length && Date.now() - start < 12_000) await Bun.sleep(50);
  expect(closed).toBe(silent.length);
  expect(Date.now() - start).toBeLessThan(9000);
});

test("only addresses in the networks of this PC are local", async () => {
  rig = await Rig.start({ trust: false });
  const own = Object.values(networkInterfaces()).flat().filter((entry) => entry !== undefined);
  const local = ["127.0.0.1", "127.9.9.9", "::1", "::ffff:127.0.0.1", ...own.map((entry) => entry.address)];
  // These networks are only for examples, so no PC has them.
  const outside = ["203.0.113.5", "::ffff:203.0.113.5", "198.51.100.1", "2001:db8::1", "8.8.8.8"];
  const { out, code } = await run("network_check", [...local, ...outside]);
  expect(code).toBe(0);
  expect(out.trim().split("\n")).toEqual([...local.map(() => "local"), ...outside.map(() => "outside")]);
});

// A private network of Linux, so that the test does not change the PC. Each address in 203.0.113.0/24 is
// reachable there, but no interface has it. CI needs sudo for this.
const unshare = process.env.ALR_SUDO_TESTS === "1" ? ["sudo", "-n", "unshare", "-n"] : ["unshare", "-rn"];
const canUnshare = !windows && Bun.spawnSync([...unshare, "ip", "link"]).exitCode === 0;
test.if(canUnshare)("a connection from outside the local network is refused", async () => {
  rig = await Rig.start({ trust: false });
  const client = `
    const closed = Promise.withResolvers();
    await Bun.connect({ hostname: process.argv[1], port: 47999, socket: {
      data() {}, error() {}, close: () => closed.resolve("refused") } });
    console.log(await Promise.race([closed.promise, Bun.sleep(1500).then(() => "accepted")]));`;
  const script = `
    ip link set lo up && ip addr add 192.168.77.1/24 dev lo && ip route add local 203.0.113.0/24 dev lo || exit 9
    "$1" run --state "$2" --address 0.0.0.0 --port 47999 & target=$!
    sleep 1
    "$3" -e "$4" 192.168.77.1
    "$3" -e "$4" 203.0.113.5
    kill $target`;
  const child = Bun.spawn([...unshare, "sh", "-c", script, "sh", program("alr-target"), join(rig.root, "private"), process.execPath, client],
    { stdin: "ignore", stdout: "pipe", stderr: "inherit" });
  expect(await new Response(child.stdout).text()).toBe("ready on port 47999\naccepted\nrefused\n");
  await child.exited;
  if (process.env.ALR_SUDO_TESTS === "1") Bun.spawnSync(["sudo", "-n", "rm", "-r", join(rig.root, "private")]);
});
