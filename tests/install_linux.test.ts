// Installs the Target Tool for real with the Setup Kit, as a person does. It changes this PC: a service, a user
// account and firewall rules. So it runs only with ALR_INSTALL_TESTS=1, on a CI runner or in a container with
// systemd. sudo must work with no password.
//
// "alr kit" makes the kit from the folder ALR_BIN. For another PC, its programs must be static.
import { afterAll, beforeAll, expect, test } from "bun:test";
import { chmodSync, copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir, userInfo } from "node:os";
import { join } from "node:path";
import { run } from "./rig";
import { controller, NEXT, OLD } from "./versions";

const active = process.platform === "linux" && process.env.ALR_INSTALL_TESTS === "1";
const PASSWORD = "correct horse battery";
const PERSON = "alr-setup-test";
const PROGRAM = "/opt/alr/bin/alr-target";
const STATE = "/var/lib/alr";
const UNIT = "/etc/systemd/system/alr-target.service";
const DEFAULT_PORT = 47820;
const OTHER_PORT = 47999;

const root = active ? mkdtempSync(join(tmpdir(), "alr setup-")) : "";
const kit = join(root, "kit");
const env = { ALR_STATE_DIR: join(root, "controller"), ALR_TEST_PASSWORD_INPUT: "1" };
let address = `127.0.0.1:${DEFAULT_PORT}`;

async function command(args: string[], input = "") {
  const child = Bun.spawn(args, { stdin: new Blob([input]), stdout: "pipe", stderr: "pipe", timeout: 120_000 });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited,
  ]);
  return { code, out, err };
}
const sudo = (...args: string[]) => command(["sudo", "-n", ...args]);
async function good(...args: string[]) {
  const result = await sudo(...args);
  if (result.code !== 0) throw new Error(`${args.join(" ")}: ${JSON.stringify(result)}`);
  return result.out;
}
const setup = (args: string[], input = "", folder = kit) =>
  command(["sudo", "-n", "env", "ALR_TEST_PASSWORD_INPUT=1", "sh", join(folder, "setup.sh"), ...args], input);
const alr = (...args: string[]) => run("alr", args, env);
const list = async () => (await good("cat", `${STATE}/trusted_controllers`)).trim();

const folderOf = process.arch === "arm64" ? "linux-arm64" : "linux-x64";

beforeAll(async () => {
  if (!active) return;
  if (existsSync(PROGRAM) || existsSync(UNIT)) throw new Error("The Target Tool is already installed on this PC.");
  const made = await alr("kit", kit);
  if (made.code !== 0) throw new Error(JSON.stringify(made));
  // A USB drive has no rights for programs.
  chmodSync(join(kit, folderOf, "alr-target"), 0o644);
  chmodSync(join(kit, "setup.sh"), 0o644);
  await good("useradd", "--create-home", "--shell", "/bin/bash", PERSON);
  await good("groupadd", "--force", "alr-setup-group");
  await good("usermod", "--append", "--groups", "alr-setup-group", PERSON);
  // A login file can write, read and start a program that stays.
  writeFileSync(join(root, "profile"), 'echo noise; echo noise >&2; read -r line\nsleep 300 &\nexport FROM_LOGIN="yes $line"\n');
  await good("cp", join(root, "profile"), `/home/${PERSON}/.bash_profile`);
});

afterAll(async () => {
  if (!active) return;
  await run("alr", ["stop"], env);
  await sudo("systemctl", "disable", "--now", "alr-target");
  await sudo("rm", "-rf", "/opt/alr", STATE, UNIT);
  await sudo("systemctl", "daemon-reload");
  await sudo("pkill", "-KILL", "-u", PERSON);
  await sudo("userdel", "--remove", PERSON);
  await sudo("groupdel", "alr-setup-group");
  rmSync(root, { recursive: true });
});

const only = test.if(active);

only("a system with no systemd gets a clear message and no change", async () => {
  // Only this command sees the empty folder.
  const result = await sudo("unshare", "--mount", "sh", "-c", 'mount -t tmpfs none /run/systemd && sh "$1" --user "$2"', "sh", join(kit, "setup.sh"), PERSON);
  expect(result.code).toBe(1);
  expect(result.err).toBe("error: This system has no supported service manager. The Target Tool needs systemd. Nothing was changed.\n");
  expect(existsSync("/opt/alr")).toBeFalse();
});

only("a wrong option, a wrong user and an incomplete kit stop the setup before a change", async () => {
  expect((await setup(["--port", "70000"])).err).toContain("--port needs a number from 1 to 65535");
  expect((await setup(["--wrong"])).err).toContain("The option --wrong is unknown");
  expect((await setup(["--user", "nobody-here"])).err).toContain("The user nobody-here is not in /etc/passwd");
  expect((await setup(["--user", "a%b"])).err).toContain("does not support");
  const empty = join(root, "empty");
  mkdirSync(empty);
  copyFileSync(join(kit, "setup.sh"), join(empty, "setup.sh"));
  expect((await setup([], "", empty)).err).toContain("The Setup Kit is not complete");
  expect(existsSync("/opt/alr")).toBeFalse();
});

only("one run makes the PC a Target", async () => {
  // The first two passwords are different, so the setup asks again.
  const result = await setup(["--user", PERSON], `${PASSWORD}\nwrong wrong wrong\n${PASSWORD}\n${PASSWORD}\n`);
  expect(result.err).toBe("error: The two passwords are different.\n");
  expect(result.code).toBe(0);
  expect(result.out).toContain(`Test: OK. The Target Tool answers on port ${DEFAULT_PORT}.`);
  expect(result.out).toContain(`Commands run as the user ${PERSON}.`);
  expect(result.out).toMatch(/The IP address of this PC:\n {2}\d+\.\d+\.\d+\.\d+ \(\S+\)\n/);
  expect((await good("systemctl", "is-enabled", "alr-target")).trim()).toBe("enabled");
  expect((await run("alr", ["connect", address], env, `${PASSWORD}\n`)).code).toBe(0);
});

only("commands run as the person, with the login files, and these cannot disturb the command", async () => {
  expect(await alr("run", address, 'id -un; pwd; echo "$HOME $FROM_LOGIN"; id -Gn | tr " " "\\n" | grep setup-group')).toEqual({
    code: 0, err: "", out: `${PERSON}\n/home/${PERSON}\n/home/${PERSON} yes \nalr-setup-group\n`,
  });
  const program = await alr("run", address, "--exec", "printenv", "FROM_LOGIN");
  expect(program).toEqual({ code: 0, out: "yes \n", err: "" });
  const input = await run("alr", ["run", address, "--stdin", "cat"], env, "for the command\n");
  expect(input).toEqual({ code: 0, out: "for the command\n", err: "" });
  const missing = await alr("run", address, "--exec", "missing-program");
  expect(missing.code).toBe(255);
  expect(missing.err).toContain("The program cannot be used: It was not found");
});

only("a login file that ends gives an error and not a wrong success", async () => {
  await good("cp", `/home/${PERSON}/.bash_profile`, join(root, "saved"));
  await good("sh", "-c", `echo 'exit 0' > /home/${PERSON}/.bash_profile`);
  const result = await alr("run", address, "echo never");
  await good("cp", join(root, "saved"), `/home/${PERSON}/.bash_profile`);
  expect(result.code).toBe(255);
  expect(result.err).toContain("The login files of the user account ended before the command started.");
});

only("each supported login shell starts a command", async () => {
  for (const shell of ["/bin/sh", "/usr/bin/zsh", "/usr/bin/fish", "/usr/sbin/nologin"]) {
    if (!existsSync(shell)) continue;
    await good("usermod", "--shell", shell, PERSON);
    const result = await alr("run", address, 'id -un; echo "a  b"');
    expect({ shell, ...result }).toEqual({ shell, code: 0, out: `${PERSON}\na  b\n`, err: "" });
  }
  await good("usermod", "--shell", "/bin/bash", PERSON);
});

only("root is an option for one command and needs no sudo", async () => {
  expect((await sudo("-l", "-U", PERSON)).out).toContain("not allowed to run sudo");
  expect(await alr("run", address, "--root", "id -u; echo $HOME")).toEqual({ code: 0, out: "0\n/root\n", err: "" });
  expect(await alr("run", address, "--root", "--exec", "id", "-un")).toEqual({ code: 0, out: "root\n", err: "" });
  expect(await alr("run", address, "id -u")).toMatchObject({ out: (await good("id", "-u", PERSON)) });
});

only("operations on files run as the person, and --root is an option for one operation", async () => {
  const home = `/home/${PERSON}`;
  const mine = join(root, "mine");
  writeFileSync(mine, "mine\n");
  expect(await alr("push", address, mine, `${home}/new/file`)).toMatchObject({ code: 0, err: "" });
  expect((await good("stat", "-c", "%U:%G", `${home}/new`, `${home}/new/file`)).trim()).toBe(`${PERSON}:${PERSON}\n${PERSON}:${PERSON}`);
  // The person has this right only from a supplementary group.
  await good("sh", "-c", 'mkdir -p /srv/alr-group && echo shared > /srv/alr-group/file && chgrp -R alr-setup-group /srv/alr-group && chmod -R o= /srv/alr-group');
  expect((await alr("read", address, "/srv/alr-group/file")).out).toBe("shared\n");
  await good("rm", "-r", "/srv/alr-group");
  expect((await alr("run", address, "ln -s /etc/shadow ~/new/shadow && ln -s /etc ~/new/etc")).code).toBe(0);
  const shadow = await good("sha256sum", "/etc/shadow");
  for (const args of [
    ["read", address, `${home}/new/shadow`], ["pull", address, `${home}/new/shadow`, join(root, "pulled")],
    ["push", address, mine, `${home}/new/shadow`], ["push", address, mine, `${home}/new/etc/alr-test`],
    ["move", address, `${home}/new/file`, `${home}/new/etc/alr-test`], ["delete", address, `${home}/new/etc/shadow`],
    ["list", address, STATE],
  ]) {
    expect({ args, ...(await alr(...args)) }).toMatchObject({ args, code: 255, err: expect.stringContaining("does not permit this access") });
  }
  expect(await good("sha256sum", "/etc/shadow")).toBe(shadow);
  expect(existsSync("/etc/alr-test")).toBeFalse();
  expect((await alr("read", address, `${home}/new/shadow`, "--root")).out).toContain("root:");
  expect(await alr("delete", address, `${home}/new`, "--folder")).toMatchObject({ code: 0, err: "" });
});

only("a long command becomes a Job, and it continues as the person after a restart of the service", async () => {
  const long = await alr("run", address, "--limit", "1", "echo one; sleep 6; id -un");
  expect(long.code).toBe(255);
  const [, number, position] = /It is now Job (\d+)\. .* --from (\d+) --follow\n$/.exec(long.err)!;
  await good("systemctl", "restart", "alr-target");
  let result = await alr("job", "read", address, number!, "--from", position!, "--follow");
  for (let i = 0; i < 60 && result.code !== 0; i++) {
    await Bun.sleep(500);
    result = await alr("job", "read", address, number!, "--from", position!, "--follow");
  }
  expect({ ...result, out: long.out + result.out }).toEqual({ code: 0, out: `one\n${PERSON}\n`, err: "" });
});

only("processes and services use the rights of the service, not of the person", async () => {
  const processes = await alr("--full", "ps", address);
  expect(processes).toMatchObject({ code: 0, err: "" });
  const helpers = processes.out.split("\n").filter((line) => line.includes("/proc/self/exe system "));
  expect(helpers.length).toBe(1);
  expect(helpers[0]!.split("\t")[2]).toBe("root");

  // The person cannot do this without root.
  await good("sh", "-c", "printf '[Service]\\nExecStart=/bin/sleep infinity\\n' > /run/systemd/system/alr-test-rights.service");
  await good("systemctl", "daemon-reload");
  try {
    expect((await alr("run", address, "systemctl --no-ask-password start alr-test-rights")).code).not.toBe(0);
    for (const [action, state] of [["start", "running"], ["restart", "running"], ["stop", "stopped"]]) {
      const result = await alr("service", address, action!, "alr-test-rights");
      expect(result).toMatchObject({ code: 0, err: "" });
      expect(result.out).toContain(`\nalr-test-rights\t${state}\t`);
    }
  } finally {
    await sudo("systemctl", "stop", "alr-test-rights");
    await sudo("rm", "/run/systemd/system/alr-test-rights.service");
    await sudo("systemctl", "daemon-reload");
  }
  for (const action of ["stop", "restart"]) {
    const { code, err } = await alr("service", address, action, "alr-target");
    expect(code).toBe(255);
    expect(err).toContain("This service is the Target Tool");
  }
  expect((await alr("ping", address)).code).toBe(0);
});

only("only root can change the program, the settings and the service", async () => {
  for (const path of ["/opt/alr", "/opt/alr/bin", PROGRAM, UNIT, STATE]) {
    expect((await good("stat", "-c", "%U:%G", path)).trim()).toBe("root:root");
    expect((await alr("run", address, `test -w ${path}`)).code).toBe(1);
  }
  expect((await good("stat", "-c", "%a", STATE)).trim()).toBe("700");
  expect((await good("sh", "-c", `find ${STATE} -type f -exec stat -c %a {} + | sort -u`)).trim()).toBe("600");
  expect((await alr("run", address, `cat ${STATE}/trusted_controllers`)).code).toBe(1);
});

only("the service starts again after a crash", async () => {
  await good("systemctl", "kill", "--signal=KILL", "alr-target");
  let result = await alr("ping", address);
  for (let i = 0; i < 60 && result.code !== 0; i++) {
    await Bun.sleep(500);
    result = await alr("ping", address);
  }
  expect(result.code).toBe(0);
});

only("a second run repairs the installation and keeps the access list, the password and the user", async () => {
  const before = await list();
  const password = await good("cat", `${STATE}/tools_password`);
  await good("sh", "-c", `rm ${PROGRAM} && echo damaged > ${PROGRAM} && chmod 777 ${PROGRAM} ${STATE}`);
  const result = await setup([]);
  expect(result).toMatchObject({ code: 0, err: "" });
  expect(result.out).toContain("The Tools Password stays the same.");
  expect(result.out).toContain(`Commands run as the user ${PERSON}.`);
  expect(await list()).toBe(before);
  expect(before).toMatch(/^[0-9a-f]{64}$/);
  expect(await good("cat", `${STATE}/tools_password`)).toBe(password);
  expect((await good("stat", "-c", "%a", PROGRAM, STATE)).trim()).toBe("755\n700");
  expect(await alr("run", address, "id -un")).toEqual({ code: 0, out: `${PERSON}\n`, err: "" });
});

only("an older Setup Kit does not replace a newer version", async () => {
  const old = join(root, "old kit");
  cpSync(kit, old, { recursive: true });
  writeFileSync(join(old, folderOf, "alr-target"), "#!/bin/sh\necho alr-target 0.0.9\n");
  const result = await setup([], "", old);
  expect(result.code).toBe(0);
  expect(result.out).toContain("is newer than the Setup Kit (0.0.9). It stays.");
  expect((await good(PROGRAM, "--version")).trim()).not.toBe("alr-target 0.0.9");
});

only("another port and a new password keep the access of the Controller", async () => {
  const before = await list();
  const password = await good("cat", `${STATE}/tools_password`);
  const result = await setup(["--port", String(OTHER_PORT), "--new-password"], "another password\nanother password\n");
  expect(result).toMatchObject({ code: 0, err: "" });
  address = `127.0.0.1:${OTHER_PORT}`;
  expect(await list()).toBe(before);
  expect(await good("cat", `${STATE}/tools_password`)).not.toBe(password);
  expect((await alr("ping", address)).code).toBe(0);
  // The next run keeps the port.
  expect((await setup([])).out).toContain(`answers on port ${OTHER_PORT}.`);
});

// On a system with none of the two firewalls, these tests are skipped.
test.if(active && existsSync("/usr/sbin/ufw"))("the firewall ufw gets a rule for the local network, and a new port replaces it", async () => {
  const wasActive = (await good("ufw", "status")).includes("Status: active");
  await good("ufw", "--force", "enable");
  try {
    expect((await setup([])).out).toContain(`The firewall ufw permits TCP port ${OTHER_PORT} from the local network.`);
    const rules = async () => (await good("ufw", "status")).split("\n").filter((line) => line.includes("alr-target"));
    const first = await rules();
    for (const network of ["10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"]) {
      expect(first.filter((line) => line.includes(network) && line.includes(`${OTHER_PORT}/tcp`))).toHaveLength(1);
    }
    expect(first.join()).not.toContain("Anywhere");
    expect((await setup(["--port", String(DEFAULT_PORT)])).code).toBe(0);
    const second = await rules();
    expect(second).toHaveLength(first.length);
    expect(second.every((line) => line.startsWith(`${DEFAULT_PORT}/tcp`))).toBeTrue();
  } finally {
    for (const network of (await good("ufw", "show", "added")).split("\n").filter((line) => line.includes("alr-target"))) {
      const source = /from (\S+)/.exec(network)![1]!;
      await sudo("ufw", "delete", "allow", "proto", "tcp", "from", source, "to", "any", "port", String(DEFAULT_PORT));
    }
    if (!wasActive) await good("ufw", "disable");
  }
});

test.if(active && existsSync("/usr/bin/firewall-cmd"))("the firewall firewalld gets a rule for the local network, and a new port replaces it", async () => {
  await good("systemctl", "start", "firewalld");
  const old = (await good("systemctl", "cat", "alr-target")).match(/^# port=(\d+)$/m)![1]!;
  const next = old === String(DEFAULT_PORT) ? OTHER_PORT : DEFAULT_PORT;
  expect((await setup([])).out).toContain(`The firewall firewalld permits TCP port ${old} from the local network.`);
  expect((await setup(["--port", String(next)])).code).toBe(0);
  for (const permanent of [[], ["--permanent"]]) {
    const rules = (await good("firewall-cmd", ...permanent, "--list-rich-rules")).trim().split("\n");
    expect(rules.every((rule) => rule.includes(`port="${next}"`) && rule.includes("source address="))).toBeTrue();
    expect(rules.some((rule) => rule.includes('"192.168.0.0/16"'))).toBeTrue();
  }
});

only("a newer Controller updates the service, a Job continues, and a version that does not start has no effect", async () => {
  const port = (await good("systemctl", "cat", "alr-target")).match(/^# port=(\d+)$/m)![1]!;
  const place = `127.0.0.1:${port}`;
  const version = async () => (await good(PROGRAM, "--version")).trim();
  const service = async () => (await good("systemctl", "show", "--property=MainPID,NRestarts,ActiveState", "alr-target")).trim();
  const newer = (kind: "next" | "broken") => {
    const cli = controller(root, "next", kind);
    return (...args: string[]) => run(cli, args, env);
  };
  const [broken, next] = [newer("broken"), newer("next")];
  const job = (await alr("job", "start", place, "sleep 5; id -un")).out.trim();
  const before = await service();
  expect(await broken("run", place, "id -un")).toEqual({ code: 0, out: `${PERSON}\n`, err: "" });
  expect(await version()).toBe(`alr-target ${OLD}`);
  await next("stop");
  expect(await next("run", place, "id -un")).toEqual({ code: 0, out: `${PERSON}\n`, err: "" });
  expect(await version()).toBe(`alr-target ${NEXT}`);
  // The service has the process number of the first process, and not of the new version.
  for (const action of ["stop", "restart"]) {
    const refused = await next("service", place, action, "alr-target");
    expect({ code: refused.code, err: refused.err }).toEqual({ code: 255, err: expect.stringContaining("This service is the Target Tool") });
  }
  expect((await next("ping", place)).code).toBe(0);
  // systemd saw no change.
  expect(await service()).toBe(before);
  expect(await next("job", "wait", place, job)).toMatchObject({ code: 0 });
  expect((await next("job", "read", place, job)).out).toContain(PERSON);
  expect((await good("stat", "-c", "%U:%G %a", PROGRAM)).trim()).toBe("root:root 755");
  expect((await good("ls", "/opt/alr/bin")).trim().split("\n")).toEqual(["alr-target", "setup.sh"]);
  expect(await good("tail", "-n", "1", "/opt/alr/bin/setup.sh")).toBe("# next\n");
  expect((await good("stat", "-c", "%U:%G %a", "/opt/alr/bin/setup.sh")).trim()).toBe("root:root 644");
  // The next start of the service uses the new file directly, and the older setup keeps it.
  expect((await setup([])).out).toContain(`The installed version ${NEXT} is newer than the Setup Kit (${OLD}). It stays.`);
  expect(await alr("run", place, "id -un")).toEqual({ code: 0, out: `${PERSON}\n`, err: "" });
});

/** Everything that the setup makes. */
const nothingIsLeft = async () => {
  for (const path of ["/opt/alr", STATE, UNIT]) expect((await sudo("test", "-e", path)).code).toBe(1);
  expect((await sudo("systemctl", "is-active", "alr-target")).code).not.toBe(0);
  expect((await sudo("systemctl", "cat", "alr-target")).code).not.toBe(0);
  if (existsSync("/usr/sbin/ufw")) expect(await good("ufw", "show", "added")).not.toContain("alr-target");
  if (existsSync("/usr/bin/firewall-cmd")) {
    for (const mode of [[], ["--permanent"]]) expect((await good("firewall-cmd", ...mode, "--list-rich-rules")).trim()).toBe("");
  }
};

only("the last Controller that removes itself also removes the Target Tool", async () => {
  if (existsSync("/usr/sbin/ufw")) await good("ufw", "--force", "enable");
  try {
    expect((await setup([])).code).toBe(0);
    address = `127.0.0.1:${(await good("cat", UNIT)).match(/^# port=(\d+)$/m)![1]}`;
    const other = { ...env, ALR_STATE_DIR: join(root, "controller2") };
    expect((await run("alr", ["connect", address], other, "another password\n")).code).toBe(0);
    const first = await run("alr", ["remove", address], other);
    await run("alr", ["stop"], other);
    expect(first).toMatchObject({ code: 0, err: "" });
    expect(first.out).toContain("Other Controllers have access, so the Target Tool stays.");
    expect((await alr("ping", address)).code).toBe(0);

    // A Job continues without the service. The second program has its own session.
    const job = await alr("job", "start", address, "setsid sleep 7771 & exec sleep 7772");
    expect(job).toMatchObject({ code: 0, err: "" });
    const running = async () => (await command(["sh", "-c", "grep -lzxs '777[12]' /proc/[0-9]*/cmdline | wc -l"])).out.trim();
    while (await running() !== "2") await Bun.sleep(50);

    // The wait for the end must work with a name too, because the Controller forgets the name.
    expect((await alr("name", address, "installed")).code).toBe(0);
    const last = await alr("remove", "installed");
    expect(last).toMatchObject({ code: 0, err: "" });
    expect(last.out).toContain("It was the last one, so the Target Tool removes itself.");
    // The service stops first, and the files are deleted a moment later.
    for (let i = 0; i < 60 && (await sudo("test", "-e", STATE)).code === 0; i++) await Bun.sleep(500);
    await nothingIsLeft();
    expect(await running()).toBe("0");
  } finally {
    if (existsSync("/usr/sbin/ufw")) await good("ufw", "disable");
  }
});

only("a person can remove the Target Tool with the Setup Kit", async () => {
  expect((await setup(["--user", PERSON], `${PASSWORD}\n${PASSWORD}\n`)).code).toBe(0);
  expect(await setup(["--remove"])).toEqual({
    code: 0, err: "", out: "The Target Tool is removed. The service, the program, the settings and the firewall rules are deleted.\n",
  });
  await nothingIsLeft();
  expect((await setup(["--remove"])).out).toBe("The Target Tool is not installed on this PC.\n");
});

// These run on each Linux system, because they stop before a change.
test.if(process.platform === "linux" && userInfo().uid !== 0)("the setup script explains its options", async () => {
  const script = join(import.meta.dir, "../kit/setup.sh");
  const help = await command(["sh", script, "--help"]);
  expect(help).toMatchObject({ code: 0, err: "" });
  expect(help.out).toContain(`The default is ${DEFAULT_PORT}`);
  for (const port of ["0", "65536", "080", "x", "", "1 2"]) {
    expect(await command(["sh", script, "--port", port])).toEqual({
      code: 1, out: "", err: "error: --port needs a number from 1 to 65535.\n",
    });
  }
  for (const args of [["--remove", "--port", "1"], ["--user", "a", "--remove"]]) {
    expect(await command(["sh", script, ...args])).toEqual({ code: 1, out: "", err: "error: --remove has no other option.\n" });
  }
  // This folder has no programs, so nothing can be installed.
  expect((await command(["sh", script])).err).toContain("The Setup Kit is not complete");
});

test.if(process.platform === "linux")("the setup script has correct Linux line ends", () => {
  expect(readFileSync(join(import.meta.dir, "../kit/setup.sh"), "utf8")).not.toContain("\r");
});
