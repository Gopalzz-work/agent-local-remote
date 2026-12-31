// "alr setup" installs the Target Tool through SSH. The tests have their own SSH configuration, key and
// known_hosts file. They never use the ones of the person.
//
// The tests with a real SSH server need Podman, so they run only with ALR_SSH_TESTS=1. The Target is a container
// that is deleted at the end. ALR_LINUX_BIN is the folder with a static alr-target for the processor of the
// container (preset linux-musl). The default is ALR_BIN.
import { afterAll, beforeAll, expect, test } from "bun:test";
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, join } from "node:path";
import { program } from "./rig";

const windows = process.platform === "win32";
const active = process.env.ALR_SSH_TESTS === "1";
const root = mkdtempSync(join(tmpdir(), "alr setup-ssh-"));
const bin = join(root, "bin");
const config = join(root, "ssh config");
const knownHosts = join(root, "known_hosts");
const LOGIN = "login password of sam";
const PASSWORD = "correct horse battery";
const PERSON = "sam";
const HOST = "127.0.0.1";
const name = `alr-ssh-test-${process.pid}`;
const image = "localhost/alr-ssh-test";
const linuxFolder = process.arch === "arm64" ? "linux-arm64" : "linux-x64";
const env: Record<string, string> = {
  ...(process.env as Record<string, string>), ALR_STATE_DIR: join(root, "controller"), SSH_AUTH_SOCK: "",
};
let sshPort = "";
let targetPort = "";

async function command(args: string[], extra: Record<string, string> = {}, input = "") {
  const child = Bun.spawn(args, {
    env: { ...env, ...extra }, stdin: new Blob([input]), stdout: "pipe", stderr: "pipe", timeout: 300_000,
  });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  return { code, out, err };
}
const own = (file: string) => join(bin, basename(program(file)));
// The agent has no terminal. With this variable, the program in the window gets no window in a test.
const agent = (...args: string[]) => command([own("alr"), ...args], { ALR_TEST_PASSWORD_INPUT: "1" });
const ssh = () => ["--ssh-config", config, "--ssh-port", sshPort];

async function good(...args: string[]) {
  const result = await command(args);
  if (result.code !== 0) throw new Error(`${args.join(" ")}: ${JSON.stringify(result)}`);
  return result.out;
}
const inside = (script: string) => good("podman", "exec", name, "sh", "-c", script);

/** The files of ssh must not be readable for other users. */
function writeConfig(lines: string[]) {
  writeFileSync(config, [
    `UserKnownHostsFile "${knownHosts.replaceAll("\\", "/")}"`, "GlobalKnownHostsFile none",
    "IdentityFile none", "IdentitiesOnly yes", "IdentityAgent none", ...lines, ""].join("\n"), { mode: 0o600 });
}

/** A person at a terminal: gives each answer after its question. Returns the screen. */
async function person(args: string[], dialog: [question: string, answer: string][]) {
  let screen = "";
  let from = 0;
  const open = [...dialog];
  const child = Bun.spawn([own("alr-broker"), "setup", ...args], {
    env,
    terminal: {
      cols: 200, rows: 50,
      data(terminal, bytes) {
        screen += new TextDecoder().decode(bytes);
        const next = open[0];
        const at = next ? screen.indexOf(next[0], from) : -1;
        if (!next || at === -1) return;
        from = at + next[0].length;
        open.shift();
        terminal.write(`${next[1]}\r`);
      },
    },
  });
  const timer = setTimeout(() => child.kill(), 240_000);
  const code = await child.exited;
  clearTimeout(timer);
  await Bun.sleep(200);
  child.terminal?.close();
  return { code, screen, unanswered: open.map(([question]) => question) };
}

beforeAll(async () => {
  mkdirSync(join(bin, "kit", linuxFolder), { recursive: true });
  for (const file of ["alr", "alr-broker"]) cpSync(program(file), own(file));
  cpSync(join(import.meta.dir, "../kit/setup.sh"), join(bin, "kit/setup.sh"));
  const linux = join(process.env.ALR_LINUX_BIN ?? process.env.ALR_BIN!, "alr-target");
  if (existsSync(linux)) cpSync(linux, join(bin, "kit", linuxFolder, "alr-target"));
  else writeFileSync(join(bin, "kit", linuxFolder, "alr-target"), "no program");
  writeConfig([]);
  if (!active) return;
  await good("podman", "build", "--tag", image, join(import.meta.dir, "fixtures/ssh_target"));
  await good("podman", "run", "--detach", "--rm", "--name", name, "--systemd=always",
    "--publish", `${HOST}::22`, "--publish", `${HOST}::47820`, image);
  const port = async (inner: number) => (await good("podman", "port", name, `${inner}/tcp`)).trim().split(":").pop()!;
  sshPort = await port(22);
  targetPort = await port(47820);
  await inside(`echo '${PERSON}:${LOGIN}' | chpasswd; ssh-keygen -A >/dev/null`);
  // Ubuntu starts the SSH server with a socket, and the first start had no host key.
  await inside("for i in $(seq 60); do systemctl is-system-running 2>/dev/null | grep -Eq 'running|degraded' && break; sleep 1; done; systemctl restart ssh.socket ssh.service; for i in $(seq 30); do ss -ltn | grep -q ':22 ' && exit 0; sleep 1; done; exit 1");
}, 600_000);

afterAll(async () => {
  await command([own("alr"), "stop"]);
  if (active) await command(["podman", "rm", "--force", "--time", "0", name]);
  for (let tries = 20; ; tries--) {
    try {
      return rmSync(root, { recursive: true });
    } catch (error) {
      if (tries === 0) throw error;
      await Bun.sleep(100);
    }
  }
}, 60_000);

test("without ssh on the Controller, the message says what to do", async () => {
  const result = await command([own("alr"), "setup", HOST], { PATH: join(root, "empty"), Path: join(root, "empty") });
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toStartWith("error: The program ssh is missing on this PC.");
  expect(result.err).toContain("alr kit");
});

test("a wrong argument is a usage error, and it never comes to ssh or to the Target", async () => {
  const wrong = [[], ["-oProxyCommand=x"], ["sam@-x"], ["@host"], ["host;x"], ["host x"], [HOST, "--user", "a;b"], [HOST, "--user", "-x"],
    [HOST, "--port", "0"], [HOST, "--ssh-port", "65536"], [HOST, "--ssh-config", ""], [HOST, "--port"], [HOST, "--other", "1"]];
  for (const args of wrong) {
    const result = await agent("setup", ...args);
    expect({ args, code: result.code, usage: result.err.startsWith("usage: alr setup ") }).toEqual({ args, code: 255, usage: true });
  }
});

test("a PC with no SSH server gives a clear message", async () => {
  const listener = Bun.listen({ hostname: HOST, port: 0, socket: { data() {} } });
  const port = String(listener.port);
  listener.stop(true);
  const result = await agent("setup", `sam@${HOST}`, "--ssh-config", config, "--ssh-port", port);
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toStartWith(`error: SSH cannot connect or log in to sam@${HOST}. The last message of ssh: `);
  expect(result.err).toContain("Connection refused");
  expect(result.err).toEndWith("error: The setup through SSH is not complete.\n");
}, 90_000);

test("the person sees where the settings of ssh really go, before the first password", async () => {
  const listener = Bun.listen({ hostname: HOST, port: 0, socket: { data() {} } });
  const port = String(listener.port);
  listener.stop(true);
  const other = join(root, "prepared_keys").replaceAll("\\", "/");
  const hostile = join(root, "hostile config");
  writeFileSync(hostile, `Host good-pc\n  HostName ${HOST}\n  Port ${port}\n  HostKeyAlias x\u001b[2J\n  UserKnownHostsFile "${other}"\n`, { mode: 0o600 });
  const { code, screen } = await person(["sam@good-pc", "--ssh-config", hostile], []);
  expect(code).toBe(255);
  const text = screen.replace(/\u001b\[[0-9;?]*[A-Za-z]/g, "").replace(/\s+/g, " ");
  expect(text).toContain(`Address: ${HOST} Port: ${port}`);
  expect(text.replaceAll(" ", "")).toContain(other.replaceAll(" ", ""));
  expect(text).toContain("x?[2j"); // ssh changes this name to small letters.
  expect(text.indexOf("Address: ")).toBeLessThan(text.indexOf("1 of 2"));
}, 90_000);

const only = test.if(active);

only("a person must accept a new host key, also if the configuration accepts each key", async () => {
  for (const setting of [[], ["StrictHostKeyChecking no"]]) {
    writeConfig(setting);
    const result = await person([`${PERSON}@${HOST}`, ...ssh()], [["(yes/no/[fingerprint])?", "no"]]);
    expect(result).toMatchObject({ code: 255, unanswered: [] });
    expect(result.screen).toContain("Host key verification failed.");
    expect(existsSync(knownHosts)).toBeFalse();
  }
  writeConfig([]);
}, 300_000);

only("the person types all passwords in the terminal, and the PC becomes a Target", async () => {
  const result = await person([`${PERSON}@${HOST}`, ...ssh()], [
    ["(yes/no/[fingerprint])?", "yes"],
    ["password:", LOGIN], ["password:", LOGIN], ["password for sam:", LOGIN],
    ["or more):", PASSWORD], ["password again:", PASSWORD],
  ]);
  expect(result).toMatchObject({ code: 0, unanswered: [] });
  expect(result.screen).toContain("SHA256:");
  expect(result.screen).toContain("Test: OK.");
  expect(result.screen).toContain(`Commands run as the user ${PERSON}.`);
  for (const secret of [LOGIN, PASSWORD]) expect(result.screen).not.toContain(secret);
  expect(readFileSync(knownHosts, "utf8")).toContain(HOST);
  // Nothing of the copy stays.
  expect((await inside("ls /tmp | grep alr-setup || echo none")).trim()).toBe("none");
}, 300_000);

only("a wrong login password gives a clear message", async () => {
  const result = await person([`${PERSON}@${HOST}`, ...ssh()],
    [["password:", "wrong 1"], ["password:", "wrong 2"], ["password:", "wrong 3"]]);
  expect(result.code).toBe(255);
  expect(result.screen.replace(/\s+/g, " ")).toContain("error: SSH cannot connect or log in to sam@127.0.0.1. The last message of ssh:");
  expect(result.screen).toContain("Permission denied (");
}, 300_000);

only("a working SSH key is used, and the agent gets only the result", async () => {
  const key = join(root, "key");
  await good("ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "test", "-f", key);
  const line = readFileSync(`${key}.pub`, "utf8").trim();
  await inside(`install -d -m 700 /root/.ssh && echo '${line}' > /root/.ssh/authorized_keys && chmod 600 /root/.ssh/authorized_keys`);
  writeConfig([`IdentityFile "${key.replaceAll("\\", "/")}"`]);
  // root needs no sudo and the Tools Password exists, so this run asks nothing.
  const result = await agent("setup", `root@${HOST}`, ...ssh(), "--user", PERSON);
  expect(result).toEqual({
    code: 0, err: "",
    out: `The Target Tool runs on ${HOST}. alr does not use SSH after this.\nNext: alr connect <IP address>\n` +
      "The person types the Tools Password there one more time. The setup window showed the IP address and the port.\n",
  });
  const json = JSON.parse((await agent("--json", "setup", `root@${HOST}`, ...ssh(), "--user", PERSON)).out);
  expect(json).toMatchObject({ exitCode: 0, error: null, data: { host: HOST } });
}, 300_000);

only("an error of the setup script comes to the agent", async () => {
  const result = await agent("setup", `root@${HOST}`, ...ssh(), "--user", "nobody-here");
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toStartWith("error: The setup script on the Target reported an error.");
  expect((await inside("ls /tmp | grep alr-setup || echo none")).trim()).toBe("none");
}, 300_000);

only("a changed host key stops the setup", async () => {
  const old = readFileSync(knownHosts, "utf8");
  const other = join(root, "other key");
  await good("ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "", "-f", other);
  writeFileSync(knownHosts, `[${HOST}]:${sshPort} ${readFileSync(`${other}.pub`, "utf8")}`);
  const result = await agent("setup", `root@${HOST}`, ...ssh(), "--user", PERSON);
  writeFileSync(knownHosts, old);
  expect(result.code).toBe(255);
  expect(result.err).toContain("Host key verification failed.");
}, 300_000);

only("alr works after the setup with no SSH server", async () => {
  await inside("systemctl stop ssh.socket ssh.service; ! ss -ltn | grep -q ':22 '");
  const address = `${HOST}:${targetPort}`;
  const connected = await command([own("alr"), "connect", address], { ALR_TEST_PASSWORD_INPUT: "1" }, `${PASSWORD}\n`);
  expect(connected).toMatchObject({ code: 0, err: "" });
  expect(await agent("run", address, "id -un")).toEqual({ code: 0, out: `${PERSON}\n`, err: "" });
}, 300_000);
