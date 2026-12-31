// The plugin: its files, the start of alr, and the archive of a release.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { chmodSync, cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join, resolve } from "node:path";
import { program, Rig, run } from "./rig";

const windows = process.platform === "win32";
const repo = resolve(import.meta.dir, "..");
const VERSION = "0.1.0";
const ARCHIVE = `alr-${VERSION}-windows-x64.tar.gz`;

/** On Windows, "bash" in PATH can be the one of WSL. Claude Code uses the one of Git. */
const bash = windows ? gitBash() : Bun.which("bash")!;
function gitBash() {
  let folder = Bun.spawnSync(["git", "--exec-path"]).stdout.toString().trim();
  while (!existsSync(join(folder, "bin/bash.exe"))) {
    if (dirname(folder) === folder) throw new Error("Git Bash is missing.");
    folder = dirname(folder);
  }
  return join(folder, "bin/bash.exe");
}

let root = "";
let plugin = "";
let server: ReturnType<typeof Bun.serve> | undefined;
let downloads = 0;
beforeEach(() => {
  root = mkdtempSync(join(tmpdir(), "alr it's "));
  plugin = join(root, "plugin");
  cpSync(join(repo, "plugin"), plugin, { recursive: true });
  rmSync(join(plugin, "programs.sha256"), { force: true });
  downloads = 0;
});
afterEach(async () => {
  await server?.stop(true);
  server = undefined;
  rmSync(root, { recursive: true });
});

const start = (args: string[], env: Record<string, string> = {}, input?: string) =>
  run(bash, [join(plugin, "bin/alr"), ...args],
    { LOCALAPPDATA: join(root, "local"), ALR_STATE_DIR: join(root, "state"), ALR_PROGRAMS_DIR: "", ...env }, input);
const script = (name: string, ...args: string[]) => run(bash, [join(repo, "release", name), ...args]);
const programs = () => {
  const folder = join(root, "local/alr/programs");
  return existsSync(folder) ? readdirSync(folder) : [];
};

/** The folder of a build, with false programs for the other systems. */
function build() {
  const bin = join(root, "bin");
  mkdirSync(bin);
  for (const name of ["script", "kit", "licenses"]) cpSync(join(dirname(program("alr")), name), join(bin, name), { recursive: true });
  for (const name of ["alr", "alr-broker", "alr-target"]) {
    // The tests run on a test build, and pack.sh refuses one. So the text that it looks for is changed here.
    const bytes = readFileSync(program(name));
    const text = "ALR_TEST_PASSWORD_INPUT";
    for (let at = bytes.indexOf(text); at >= 0; at = bytes.indexOf(text)) bytes.write("X", at);
    writeFileSync(join(bin, `${name}.exe`), bytes);
    chmodSync(join(bin, `${name}.exe`), 0o755);
  }
  writeFileSync(join(root, "x64"), "program for x64");
  writeFileSync(join(root, "arm64"), "program for arm64");
  return bin;
}
const pack = (bin: string) => script("pack.sh", VERSION, bin, join(root, "x64"), join(root, "arm64"), join(root, "out"));

/** A release on a server of this PC. Returns the environment that selects it. */
async function release() {
  expect(await pack(build())).toMatchObject({ code: 0, err: "" });
  expect(await script("pin.sh", join(root, "out/SHA256SUMS"), plugin)).toMatchObject({ code: 0, err: "" });
  server = Bun.serve({
    hostname: "127.0.0.1", port: 0,
    fetch(request) {
      downloads++;
      const file = Bun.file(join(root, "out", basename(new URL(request.url).pathname)));
      return file.size > 0 ? new Response(file) : new Response("missing", { status: 404 });
    },
  });
  return { ALR_DOWNLOAD_URL: `http://127.0.0.1:${server.port}` };
}

test.if(windows)("the first use gets the programs, and later uses need no network", async () => {
  const env = await release();
  const first = await start(["--version"], env);
  expect(first).toMatchObject({ code: 0, out: expect.stringMatching(/^alr 0\.1\.0\r?\n$/) });
  expect(first.err).toStartWith("note: The first use of alr 0.1.0 gets its programs from http://127.0.0.1:");
  await server!.stop(true);
  expect(await start(["--version"], env)).toMatchObject({ code: 0, err: "" });
  expect(downloads).toBe(1);
  // The programs are complete.
  const kit = await start(["kit", join(root, "usb")]);
  expect(kit).toMatchObject({ code: 0, err: "" });
  expect(readFileSync(join(root, "usb/linux-arm64/alr-target"), "utf8")).toBe("program for arm64");
  const folder = (await start(["--folder"])).out.trim();
  expect(existsSync(join(folder, "script/alr.d.ts"))).toBe(true);
});

test.if(windows)("commands at the same time can all be the first use", async () => {
  const env = await release();
  const results = await Promise.all(Array.from({ length: 5 }, () => start(["--version"], env)));
  expect(results.map((one) => one.code)).toEqual([0, 0, 0, 0, 0]);
  expect(programs()).toHaveLength(1);
});

test.if(windows)("a file with a wrong hash is refused and deleted", async () => {
  const env = await release();
  const archive = join(root, "out", ARCHIVE);
  const bytes = readFileSync(archive);
  bytes.writeUInt8(bytes.readUInt8(1000) ^ 1, 1000);
  writeFileSync(archive, bytes);
  const result = await start(["--version"], env);
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toMatch(/\nerror: The SHA-256 hash of http.* is wrong\. The file was deleted and nothing was installed\./);
  expect(programs()).toEqual([]);
});

test.if(windows)("a failed download installs nothing, and the next use tries again", async () => {
  const env = await release();
  renameSync(join(root, "out", ARCHIVE), join(root, "archive"));
  const missing = await start(["--version"], env);
  expect(missing).toMatchObject({ code: 255, out: "" });
  expect(missing.err).toContain("error: The programs cannot be downloaded from http://127.0.0.1:");
  expect(programs()).toEqual([]);
  renameSync(join(root, "archive"), join(root, "out", ARCHIVE));
  expect((await start(["--version"], env)).code).toBe(0);
});

test("without a release, the plugin tells how to build the programs", async () => {
  const result = await start(["targets"]);
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toMatch(/^error: This version of the plugin has no programs, .*ALR_PROGRAMS_DIR/);
});

test("a build from source works, with paths of a Linux Target, input and exit codes", async () => {
  const rig = await Rig.start();
  try {
    const env = { ...rig.env, ALR_PROGRAMS_DIR: dirname(program("alr")) };
    const code = "console.log(JSON.stringify(process.argv.slice(1)), await Bun.stdin.text()); process.exit(7)";
    const args = ["/etc/hosts", "--path=/tmp/a", "it's \"a\" $b", ""];
    const result = await start(["run", rig.address, "--stdin", "--exec", process.execPath, "-e", code, ...args], env, "input");
    expect(result).toEqual({ code: 7, out: `${JSON.stringify(args)} input\n`, err: "" });
  } finally {
    await rig.stop();
  }
});

test("a wrong ALR_PROGRAMS_DIR is an error", async () => {
  const result = await start(["targets"], { ALR_PROGRAMS_DIR: root });
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toMatch(/^error: ALR_PROGRAMS_DIR is .*, but alr is not there\.\n$/);
});

test("a clear message appears if Bun is missing", async () => {
  // Git Bash adds its own folders. They have no Bun.
  const path = windows ? join(process.env.SystemRoot ?? "C:/Windows", "System32") : "/usr/bin:/bin";
  const env = { ALR_PROGRAMS_DIR: dirname(program("alr")), PATH: path, Path: path, HOME: root, USERPROFILE: root };
  const result = await start(["script"], env, "console.log(1)");
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toMatch(/^error: Bun is missing on this PC\..*https:\/\/bun\.com/);
});

test("an archive has the programs for all systems, the scripts, the licenses and the hashes", async () => {
  expect(await pack(build())).toMatchObject({ code: 0, err: "" });
  mkdirSync(join(root, "unpacked"));
  const unpack = await run(bash, ["-c", 'tar -xzf - -C "$1" <"$2"', "-", join(root, "unpacked").replaceAll("\\", "/"), join(root, "out", ARCHIVE)]);
  expect(unpack).toMatchObject({ code: 0, err: "" });
  const top = join(root, "unpacked", `alr-${VERSION}`);
  const hash = (path: string) => new Bun.CryptoHasher("sha256").update(readFileSync(path)).digest("hex");
  const hashes = new Map(readFileSync(join(top, "SHA256SUMS"), "utf8").trim().split("\n").map((line) => [line.slice(66), line.slice(0, 64)]));
  const required = [
    "alr.exe", "alr-broker.exe", "script/main.ts", "script/alr.d.ts",
    "kit/setup.ps1", "kit/setup.sh", "kit/windows-x64/alr-target.exe", "kit/linux-x64/alr-target", "kit/linux-arm64/alr-target",
    "licenses/OpenSSL.txt", "licenses/LZ4.txt", "licenses/musl.txt", "licenses/LGPL-3.0.txt", "licenses/GPL-3.0.txt",
  ];
  for (const file of required) expect(hashes.get(file)).toBe(hash(join(top, file)));
  const all = readdirSync(top, { recursive: true, withFileTypes: true }).filter((entry) => entry.isFile());
  expect(hashes.size).toBe(all.length - 1); // Not its own.
  expect(readFileSync(join(top, "licenses/OpenSSL.txt"), "utf8")).toContain("Apache License");
  expect(readFileSync(join(top, "licenses/LZ4.txt"), "utf8")).toContain("Yann Collet");
  expect(readFileSync(join(root, "out/SHA256SUMS"), "utf8")).toBe(`${hash(join(root, "out", ARCHIVE))}  ${ARCHIVE}\n`);
});

test("a test build and a build with no license cannot be packed", async () => {
  const bin = build();
  writeFileSync(join(root, "x64"), "\0ALR_TEST_PASSWORD_INPUT\0");
  const refused = await pack(bin);
  expect(refused.code).toBe(1);
  expect(refused.err).toContain("test build");
  writeFileSync(join(root, "x64"), "program");
  rmSync(join(bin, "licenses/LZ4.txt"));
  expect((await pack(bin)).err).toContain("The license LZ4.txt is missing.");
  expect(readdirSync(join(root, "out"))).toEqual([]);
});

test("the names and versions of the plugin files agree", () => {
  const json = (path: string) => JSON.parse(readFileSync(join(repo, path), "utf8"));
  const manifest = json("plugin/.claude-plugin/plugin.json");
  const market = json(".claude-plugin/marketplace.json");
  expect(market.plugins).toMatchObject([{ name: manifest.name, source: "./plugin" }]);
  const pin = join(repo, "plugin/programs.sha256");
  if (existsSync(pin)) expect(readFileSync(pin, "utf8")).toContain(`  alr-${manifest.version}-windows-x64.tar.gz\n`);
  else expect(manifest.version).toBe("0.0.0");
});

test("the skill uses only commands that exist, and names no test variable", async () => {
  const folder = join(repo, "plugin/skills/remote-pc");
  const usage = (await run("alr", [])).err;
  expect(readFileSync(join(repo, "README.md"), "utf8")).not.toContain("ALR_TEST");
  for (const file of readdirSync(folder)) {
    const text = readFileSync(join(folder, file), "utf8");
    expect(text).not.toContain("ALR_TEST");
    for (const [, name] of text.matchAll(/(?:^|`|"\$\()alr (?:--\w+ )?([a-z]+(?: (?:start|list|read|wait|send|stop)\b)?)/gm)) {
      const word = name!.startsWith("job ") ? name! : name!.split(" ")[0]!;
      expect(usage).toContain(`alr ${word}`);
    }
  }
});
