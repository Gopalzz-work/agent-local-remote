import { dlopen, type Pointer } from "bun:ffi";
import { afterAll, beforeAll, expect, test } from "bun:test";
import {
  chmodSync, closeSync, existsSync, ftruncateSync, lstatSync, mkdirSync, openSync, readdirSync, readFileSync, rmSync,
  statSync, symlinkSync, writeFileSync, writeSync,
} from "node:fs";
import { dirname, join, relative } from "node:path";
import { Client, hello, open, packet, result, Type } from "./broker_client";
import { program, Rig, unfinished } from "./rig";

const ERROR = 255;
const windows = process.platform === "win32";

// The tests use one Target. Each test has its own folder: the Controller side is "here", the Target side "there".
let rig: Rig;
beforeAll(async () => {
  rig = await Rig.start();
});
afterAll(() => rig.stop());

function place(name: string) {
  const root = join(rig.root, name);
  const [here, there] = [join(root, "here"), join(root, "there")];
  mkdirSync(here, { recursive: true });
  mkdirSync(there);
  return { root, here, there };
}
function put(path: string, content: string | Uint8Array = "text\n") {
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, content);
  return path;
}
const push = (...args: string[]) => rig.alr("push", rig.address, ...args);
const pull = (...args: string[]) => rig.alr("pull", rig.address, ...args);
const bytes = (size: number) => new Uint8Array(size).map((_, i) => (i * 7 + (i >> 8) + (i >> 16)) & 0xff);

/** Each entry below a folder, with the hash of each file. */
function content(root: string) {
  const names = readdirSync(root, { recursive: true, withFileTypes: true });
  return names.map((entry) => {
    const path = join(entry.parentPath, entry.name);
    const hash = entry.isFile() ? Bun.hash(readFileSync(path)).toString() : "folder";
    return `${relative(root, path).replaceAll("\\", "/")} ${hash}`;
  }).sort();
}
/** The files of a copy that is not complete. */
const rest = unfinished;
async function until(what: () => boolean) {
  for (let i = 0; i < 400 && !what(); i++) await Bun.sleep(50);
  expect(what()).toBe(true);
}

test("a file copies in both directions with the same bytes", async () => {
  const { here, there } = place("files");
  for (const size of [0, 1, 16384, 16385, 5_000_001]) {
    const first = put(join(here, `${size}.bin`), bytes(size));
    const second = join(there, "new folder", `${size} \u03a9.bin`);
    const third = join(here, "back", `${size}.bin`);
    const answer = { code: 0, out: `copied 1 files, 0 folders, ${size} bytes\n`, err: "" };
    expect(await push(first, second)).toEqual(answer);
    expect(await pull(second, third)).toEqual(answer);
    expect(Buffer.compare(readFileSync(second), bytes(size))).toBe(0);
    expect(Buffer.compare(readFileSync(third), bytes(size))).toBe(0);
  }
});

test("a folder copies in both directions with all its content", async () => {
  const { here, there } = place("folders");
  const source = join(here, "source");
  put(join(source, "a.txt"), "a");
  put(join(source, "empty.txt"), "");
  put(join(source, "with space", "\u65e5\u672c \u03a9.bin"), bytes(200_000));
  put(join(source, ".hidden", "one", "two", "three.txt"));
  put(join(source, ...Array(12).fill("a long folder name for a path of more than 260"), "deep.txt"));
  mkdirSync(join(source, "empty folder"));
  for (let i = 0; i < 300; i++) put(join(source, "many", `${i}.txt`), `${i}\n`.repeat(i));
  const expected = content(source);
  expect(expected).toHaveLength(323);

  const pushed = await push(source, join(there, "new", "copy"));
  expect(pushed).toMatchObject({ code: 0, err: "" });
  expect(pushed.out).toMatch(/^copied 305 files, 19 folders, \d+ bytes\n$/);
  expect(content(join(there, "new", "copy"))).toEqual(expected);
  const pulled = await pull(join(there, "new", "copy"), join(here, "back"));
  expect(pulled).toEqual(pushed);
  expect(content(join(here, "back"))).toEqual(expected);
});

test("a copy to an existing folder replaces the same files and keeps the other files", async () => {
  const { here, there } = place("merge");
  put(join(here, "same.txt"), "new");
  put(join(here, "sub", "added.txt"), "added");
  put(join(there, "same.txt"), "old and longer");
  put(join(there, "sub", "other.txt"), "other");
  // The separator at the end has no effect.
  expect((await push(here + "/", there + "/")).code).toBe(0);
  expect(readFileSync(join(there, "same.txt"), "utf8")).toBe("new");
  expect(readFileSync(join(there, "sub", "added.txt"), "utf8")).toBe("added");
  expect(readFileSync(join(there, "sub", "other.txt"), "utf8")).toBe("other");
});

test("a relative path on this PC starts at the current folder", async () => {
  const { here, there } = place("relative");
  put(join(here, "a.txt"));
  const child = Bun.spawn([program("alr"), "push", rig.address, "a.txt", join(there, "a.txt")], {
    env: { ...process.env, ...rig.env }, cwd: here, stdout: "ignore", stderr: "inherit",
  });
  expect(await child.exited).toBe(0);
  expect(existsSync(join(there, "a.txt"))).toBe(true);
});

test("wrong paths give a clear error with the path and the PC", async () => {
  const { here, there } = place("wrong");
  const file = put(join(here, "file.txt"));
  const missing = join(here, "missing");
  expect(await push(missing, join(there, "x"))).toEqual({
    code: ERROR, out: "", err: `error: The file or its folder does not exist. Path: ${missing} (on this PC)\n` });
  expect((await pull(join(there, "missing"), join(here, "x"))).err).toBe(
    `error: The file or its folder does not exist. Path: ${join(there, "missing")}\n`);
  expect((await push(file, there)).err).toBe(`error: The path is a folder. Path: ${there}\n`);
  const target = put(join(there, "file.txt"));
  expect((await push(here, target)).err).toBe(`error: The path is not a folder. Path: ${target}\n`);
  expect((await push(file, "relative.txt")).err).toBe("error: The path of the file must be a full path.\n");
  expect((await pull(target, here)).err).toBe(`error: The path is a folder. Path: ${here} (on this PC)\n`);
  expect(rest(there)).toEqual([]);
});

test("a file and a folder with the same name do not replace each other", async () => {
  const { here, there } = place("kinds");
  put(join(here, "one", "name"));
  put(join(here, "two", "name", "file.txt"));
  put(join(there, "one", "name", "file.txt"));
  put(join(there, "two", "name"));
  expect((await push(join(here, "one"), join(there, "one"))).err).toStartWith("error: The path is a folder.");
  expect((await push(join(here, "two"), join(there, "two"))).err).toStartWith("error: The path is not a folder.");
});

function largeFile(path: string, size: number) {
  const file = openSync(path, "w");
  ftruncateSync(file, size);
  writeSync(file, "the end", size - 7);
  closeSync(file);
  return path;
}

test("commands work during a large copy", async () => {
  const { here, there } = place("large");
  const source = largeFile(join(here, "large.bin"), 512 * 1024 * 1024);
  const copy = rig.start("push", rig.address, source, join(there, "large.bin"));
  await until(() => rest(there).length > 0);
  let commands = 0;
  while (copy.exitCode === null) {
    expect((await rig.alr("ping", rig.address)).code).toBe(0);
    if (copy.exitCode === null) commands++;
  }
  expect(await copy.exited).toBe(0);
  expect(commands).toBeGreaterThan(1);
  expect(statSync(join(there, "large.bin")).size).toBe(512 * 1024 * 1024);
  rmSync(dirname(here), { recursive: true });
}, 300_000);

test("a stopped copy leaves the old file and no file that looks complete", async () => {
  const { root, here, there } = place("stopped");
  const [mine, theirs] = [join(here, "large.bin"), join(there, "large.bin")];
  largeFile(mine, 512 * 1024 * 1024);
  put(theirs, "old");
  const pushing = rig.start("push", rig.address, mine, theirs);
  await until(() => rest(there).length > 0);
  pushing.kill();
  await pushing.exited;
  await until(() => rest(there).length === 0);
  expect(readFileSync(theirs, "utf8")).toBe("old");

  const back = join(here, "back");
  mkdirSync(back);
  const pulling = rig.start("pull", rig.address, mine, join(back, "large.bin"));
  await until(() => rest(back).length > 0);
  pulling.kill();
  await pulling.exited;
  // The process had no time to delete its temporary file, so the system does it.
  await until(() => readdirSync(back).length === 0);
  rmSync(root, { recursive: true });
}, 300_000);

test("a copy that loses the Target gives an error and deletes the incomplete file", async () => {
  const { root, here, there } = place("lost");
  const source = largeFile(join(there, "large.bin"), 512 * 1024 * 1024);
  const back = join(here, "back");
  mkdirSync(back);
  const pulling = rig.open("pull", rig.address, source, join(back, "large.bin"));
  await until(() => rest(back).length > 0);
  await rig.stopTarget();
  expect(await pulling.exited).toBe(ERROR);
  expect(await new Response(pulling.stderr).text()).toStartWith("error: ");
  expect(readdirSync(back)).toEqual([]);
  await rig.startTarget();
  rmSync(root, { recursive: true });
}, 300_000);

/** The largest memory of a process that runs. */
async function memory(id: number) {
  if (!windows) return Number(/VmHWM:\s+(\d+)/.exec(readFileSync(`/proc/${id}/status`, "utf8"))![1]) * 1024;
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-Command", `(Get-Process -Id ${id}).PeakWorkingSet64`]);
  return Number(await new Response(child.stdout).text());
}

/** The largest memory of a program. Waits for its end. */
async function memoryUntilEnd(child: ReturnType<typeof rig.start>) {
  if (windows) {
    await child.exited;
    return child.resourceUsage()!.maxRSS;
  }
  // On Linux, maxRSS also contains the memory that this test process had at the start of the program.
  let largest = 0;
  while (child.exitCode === null) {
    const status = existsSync(`/proc/${child.pid}/status`) ? readFileSync(`/proc/${child.pid}/status`, "utf8") : "";
    const found = /VmHWM:\s+(\d+)/.exec(status);
    if (found) largest = Number(found[1]) * 1024;
    await Bun.sleep(20);
  }
  return largest;
}

// It needs 9 GB on the disk and some minutes.
test.skipIf(process.env.ALR_LARGE_TESTS !== "1")("a file of more than 4 GB copies with constant memory", async () => {
  const { root, here, there } = place("huge");
  const size = 4 * 1024 ** 3 + 12_345;
  const source = largeFile(join(here, "huge.bin"), size);
  const file = openSync(source, "r+");
  for (const position of [0, 1024 ** 3, 4 * 1024 ** 3 - 3]) writeSync(file, `position ${position}`, position);
  closeSync(file);
  const hash = async (path: string) => {
    const hasher = new Bun.CryptoHasher("sha256");
    for await (const part of Bun.file(path).stream()) hasher.update(part);
    return hasher.digest("hex");
  };
  const expected = await hash(source);
  const copies = [["push", source, join(there, "huge.bin")], ["pull", join(there, "huge.bin"), join(here, "back.bin")]];
  for (const [command, from, to] of copies) {
    const child = rig.start(command, rig.address, from, to);
    const largest = await memoryUntilEnd(child);
    expect(await child.exited).toBe(0);
    expect(largest).toBeGreaterThan(0);
    expect(largest).toBeLessThan(64 * 1024 * 1024);
    expect(statSync(to).size).toBe(size);
    expect(await hash(to)).toBe(expected);
    rmSync(from);
  }
  expect(await memory(rig.targetProcess)).toBeLessThan(128 * 1024 * 1024);
  rmSync(root, { recursive: true });
}, 1_800_000);

test("links in the source are not copied, and the command says it", async () => {
  const { here, there } = place("links");
  const source = join(here, "source");
  put(join(here, "secret", "file.txt"));
  put(join(source, "sub", "file.txt"));
  symlinkSync(join(here, "secret"), join(source, "sub", "link"), "junction");
  symlinkSync(source, join(source, "loop"), "junction");
  const links = ["sub/link", "loop"].map((path) => `not copied, because it is a link: ${path}`).sort();
  const lines = (text: string) => text.trimEnd().split("\n").sort();
  const pushed = await push(source, join(there, "copy"));
  expect(pushed).toMatchObject({ code: 0, out: "copied 1 files, 2 folders, 5 bytes, not copied: 2\n" });
  expect(lines(pushed.err)).toEqual(links);
  const pulled = await pull(source, join(here, "copy"));
  expect(pulled.out).toBe(pushed.out);
  expect(lines(pulled.err)).toEqual(links);
  expect(content(join(there, "copy"))).toEqual(content(join(here, "copy")));
  expect(readdirSync(join(there, "copy"))).toEqual(["sub"]);
  // A link that the person names is followed.
  expect((await push(join(source, "sub", "link"), join(there, "named"))).code).toBe(0);
  expect(readdirSync(join(there, "named"))).toEqual(["file.txt"]);
});

test("a copy does not follow a link in the destination folder", async () => {
  const { here, there } = place("link in destination");
  const outside = join(there, "outside");
  mkdirSync(outside);
  mkdirSync(join(there, "copy"));
  put(join(here, "link", "file.txt"));
  symlinkSync(outside, join(there, "copy", "link"), "junction");
  const refused = `error: There is a link at this place. A copy does not follow links in the destination folder. Path: `;
  expect((await push(here, join(there, "copy"))).err).toBe(`${refused}${join(there, "copy", "link")}\n`);
  expect((await pull(here, join(there, "copy"))).err).toBe(`${refused}${join(there, "copy", "link")} (on this PC)\n`);
  expect(readdirSync(outside)).toEqual([]);
});

test.skipIf(windows)("Linux permissions stay the same in both directions", async () => {
  const { here, there } = place("permissions");
  const source = join(here, "source");
  const modes: Record<string, number> = {
    "run.sh": 0o755, "private.txt": 0o600, "read-only.txt": 0o444, "group.txt": 0o664, closed: 0o700, "read-only": 0o555 };
  put(join(source, "closed", "a.txt"));
  put(join(source, "read-only", "a.txt"));
  for (const name of Object.keys(modes)) {
    if (!existsSync(join(source, name))) put(join(source, name));
    chmodSync(join(source, name), modes[name]);
  }
  const special = put(join(source, "special"));
  chmodSync(special, 0o4755);
  modes.special = 0o755; // The new file can have another owner, so this right is not safe.
  const mode = (path: string) => lstatSync(path).mode & 0o7777;
  expect((await push(source, join(there, "copy"))).code).toBe(0);
  expect((await pull(join(there, "copy"), join(here, "back"))).code).toBe(0);
  for (const folder of [join(there, "copy"), join(here, "back")]) {
    for (const name of Object.keys(modes)) expect([name, mode(join(folder, name))]).toEqual([name, modes[name]]);
  }
  // A second copy replaces a read-only file. An existing folder keeps its permissions.
  chmodSync(join(there, "copy"), 0o770);
  chmodSync(join(there, "copy", "run.sh"), 0o600);
  for (const path of [source, join(there, "copy"), join(here, "back")]) chmodSync(join(path, "read-only"), 0o755);
  expect((await push(source, join(there, "copy"))).code).toBe(0);
  expect(mode(join(there, "copy"))).toBe(0o770);
  expect(mode(join(there, "copy", "run.sh"))).toBe(0o755);
});

test("--executable gives scripts the execute permission", async () => {
  const { here, there } = place("executable");
  for (const name of ["a.sh", "b.txt", "tool", "sub/c.sh"]) put(join(here, name));
  const executable = ["--executable", "*.sh", "--executable", "t??l"];
  expect((await push(here, join(there, "copy"), ...executable)).code).toBe(0);
  expect((await push(join(here, "a.sh"), join(there, "one"), ...executable)).code).toBe(0);
  if (windows) return; // Windows has no such permission.
  const mask = process.umask();
  const mode = (name: string) => statSync(join(there, name)).mode & 0o777;
  for (const name of ["copy/a.sh", "copy/tool", "copy/sub/c.sh", "one"]) expect(mode(name) & 0o111).toBe(0o111 & ~mask);
  expect(mode("copy/b.txt") & 0o111).toBe(0);
});

test.skipIf(windows)("a copy from Windows keeps the permissions of an old file and can add the execute permission", async () => {
  const { there } = place("from windows");
  const old = put(join(there, "run.sh"), "old");
  chmodSync(old, 0o640);
  expect((await send(there, folder(""), file("run.sh", 0xffffffff), fileEnd(0), folderEnd())).status).toBe(0);
  expect(statSync(old).mode & 0o777).toBe(0o640);
  expect((await send(there, folder(""), file("run.sh", 0xfffffffe), fileEnd(0), folderEnd())).status).toBe(0);
  expect(statSync(old).mode & 0o777).toBe(0o750);
});

test.skipIf(windows)("a pipe in the source is not copied", async () => {
  const { here, there } = place("special");
  await Bun.$`mkfifo ${join(here, "pipe")}`;
  const pushed = await push(here, join(there, "copy"));
  expect(pushed).toMatchObject({ code: 0, err: "not copied, because it is not a normal file: pipe\n" });
});

// Records of common/copy.h that no correct program sends.
type Part = { channel: number; data: Uint8Array };
function record(kind: number, value: Uint8Array): Part {
  return { channel: 0, data: new Uint8Array([kind, value.length >> 8, value.length & 0xff, ...value]) };
}
function named(kind: number, name: string | Uint8Array, mode: number) {
  const value = Buffer.concat([new Uint8Array(4), typeof name === "string" ? Buffer.from(name) : name]);
  value.writeUInt32BE(mode);
  return record(kind, value);
}
const folder = (name: string, mode = 0xffffffff) => named(1, name, mode);
const file = (name: string | Uint8Array, mode = 0xffffffff) => named(2, name, mode);
const folderEnd = () => record(3, new Uint8Array());
const fileEnd = (size: number) => record(4, new Uint8Array([0, 0, 0, 0, 0, 0, size >> 8, size & 0xff]));
const data = (text: string): Part => ({ channel: 1, data: Buffer.from(text) });

/** Sends the records to the Target Tool as a Controller. */
async function send(path: string, ...parts: Part[]) {
  await rig.alr("ping", rig.address);
  const client = await Client.connect(rig.endpoint);
  client.send(hello(), open(1, 50, rig.address, Buffer.from(path)),
    ...parts.map((part) => packet(Type.data, part.data, { stream: 1, channel: part.channel })),
    packet(Type.end, undefined, { stream: 1 }));
  const answer = result((await client.next((item) => item.type === Type.result))!);
  client.close();
  return answer;
}

/** The pipes of this process belong to its user. Without this, the pipes of an administrator belong to the group of the
 * administrators, and alr refuses a Broker that another account owns. */
function ownNewPipes() {
  const { symbols: kernel } = dlopen("kernel32.dll", {
    GetCurrentProcess: { returns: "ptr" }, CloseHandle: { args: ["ptr"], returns: "i32" },
  });
  const { symbols: access } = dlopen("advapi32.dll", {
    OpenProcessToken: { args: ["ptr", "u32", "ptr"], returns: "i32" },
    GetTokenInformation: { args: ["ptr", "i32", "ptr", "u32", "ptr"], returns: "i32" },
    SetTokenInformation: { args: ["ptr", "i32", "ptr", "u32"], returns: "i32" },
  });
  const [TOKEN_QUERY, TOKEN_ADJUST_DEFAULT, TokenUser, TokenOwner] = [0x8, 0x80, 1, 4];
  const token = new BigUint64Array(1);
  const user = new Uint8Array(256); // TOKEN_USER starts with the pointer that TOKEN_OWNER has.
  const size = new Uint32Array(1);
  if (!access.OpenProcessToken(kernel.GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, token)) throw new Error("No token");
  const handle = Number(token[0]) as Pointer;
  const good = access.GetTokenInformation(handle, TokenUser, user, user.length, size)
    && access.SetTokenInformation(handle, TokenOwner, user, size[0]!);
  kernel.CloseHandle(handle);
  if (!good) throw new Error("The owner of new pipes did not change.");
}
if (windows) ownNewPipes();

/** Runs alr pull with a false Broker that sends the records. */
async function pullFrom(path: string, ...parts: Part[]) {
  const state = join(rig.root, `false ${crypto.randomUUID().slice(0, 8)}`);
  mkdirSync(state);
  const endpoint = windows ? `\\\\.\\pipe\\alr-test-${crypto.randomUUID()}` : join(state, "s");
  let received = 0;
  const listener = Bun.listen<undefined>({
    unix: endpoint,
    socket: {
      data(socket, input) {
        // HELLO and OPEN. Their size does not matter here.
        const first = received === 0;
        received += input.length;
        if (first) socket.write(hello());
        if (!first || input.length > 60) {
          for (const part of parts) socket.write(packet(Type.data, part.data, { stream: 1, channel: part.channel }));
          socket.write(packet(Type.result, new Uint8Array(8), { stream: 1 }));
        }
      },
    },
  });
  writeFileSync(join(state, "broker.endpoint"), endpoint);
  const child = Bun.spawn([program("alr"), "pull", "10.0.0.1", "/source", path], {
    env: { ...process.env, ALR_STATE_DIR: state }, stdout: "pipe", stderr: "pipe", timeout: 30_000,
  });
  const [err, code] = [await new Response(child.stderr).text(), await child.exited];
  listener.stop(true);
  return { code, err };
}

const hostile = [
  "..", ".", "", "../outside.txt", "sub/../../outside.txt", "a/b", "/outside.txt", "//server/share/x",
  ...(windows ? [
    "..\\outside.txt", "a\\b", "\\outside.txt", "\\\\server\\share\\x", "C:\\outside.txt", "C:outside.txt", "C:", "file.txt:stream",
    "file.txt::$DATA", "CON", "nul", "NUL.txt", "aux.tar.gz", "COM1", "com9.log", "LPT1 .txt", "COM\u00b9", "CONOUT$", "PRN ",
    "ends with a dot.", "ends with a space ", "...", "a*b", "a?b", "a<b", "a|b", 'a"b', "line\nend", "tab\t",
  ] : []),
];

test("a name from the Controller cannot leave the destination folder", async () => {
  const { root, there } = place("hostile put");
  const copy = join(there, "copy");
  for (const name of hostile) {
    for (const entry of [[file(name), data("x"), fileEnd(1)], [folder(name), folderEnd()]]) {
      const answer = await send(copy, folder(""), ...entry, folderEnd());
      expect([name, answer.status, answer.text]).toEqual([name, 1, expect.stringContaining("This system does not permit the name.")]);
    }
  }
  expect(readdirSync(copy)).toEqual([]);
  expect(content(root)).toEqual(["here folder", "there folder", "there/copy folder"]);
}, 120_000);

test("a name from the Target cannot leave the destination folder", async () => {
  const { root, here } = place("hostile get");
  const copy = join(here, "copy");
  for (const name of hostile) {
    const answer = await pullFrom(copy, folder(""), file(name), data("x"), fileEnd(1), folderEnd());
    expect([name, answer]).toEqual(
      [name, { code: ERROR, err: expect.stringContaining("error: This system does not permit the name.") }]);
  }
  expect(content(root)).toEqual(["here folder", "here/copy folder", "there folder"]);
  // The same false Broker with correct records works, so the errors above come from the names.
  expect(await pullFrom(copy, folder(""), file("ok.txt"), data("x"), fileEnd(1), folderEnd())).toEqual({ code: 0, err: "" });
  expect(readFileSync(join(copy, "ok.txt"), "utf8")).toBe("x");
}, 120_000);

test("records in a wrong order are refused and leave no file", async () => {
  const { there } = place("wrong records");
  const wrong: Part[][] = [
    [file("name"), data("x"), fileEnd(1)], [folder("name"), folderEnd()], [data("x")], [folderEnd()],
    [folder(""), folderEnd(), folderEnd()], [folder(""), folderEnd(), file(""), fileEnd(0)],
    [folder(""), file("a"), data("xy"), fileEnd(1)], [folder(""), file("a"), file("b")], [folder(""), file("a"), folderEnd()],
    [folder(""), fileEnd(0)], [folder(""), file(new Uint8Array([97, 0, 98]))], [record(9, new Uint8Array())],
    [record(1, new Uint8Array(3))], [{ channel: 2, data: new Uint8Array(1) }],
    [{ channel: 0, data: new Uint8Array([1, 0xff, 0xff, 0]) }], [folder(""), file("a"), data("x")], [folder("")], [],
  ];
  for (const parts of wrong) {
    const answer = await send(join(there, "copy"), ...parts);
    expect(answer.status).toBeGreaterThan(0);
    expect(answer.text).toMatch(/^The (data of the copy is not correct|copy is not complete)[.]$/);
  }
  expect(existsSync(join(there, "copy")) ? readdirSync(join(there, "copy")) : []).toEqual([]);
});

test("a record can come in small parts", async () => {
  const { there } = place("parts");
  const all = [folder(""), file("a.txt")].map((part) => part.data);
  const single = [...Buffer.concat(all)].map((byte): Part => ({ channel: 0, data: new Uint8Array([byte]) }));
  expect((await send(there, ...single, data("abc"), fileEnd(3), folderEnd())).status).toBe(0);
  expect(readFileSync(join(there, "a.txt"), "utf8")).toBe("abc");
});

test.skipIf(!windows)("two names that differ only in upper and lower case do not become one file", async () => {
  const { there } = place("case");
  const answer = await send(there, folder(""), file("a.txt"), fileEnd(0), file("A.txt"), fileEnd(0), folderEnd());
  expect(answer.text).toStartWith("The folder has an entry with the same name in other upper and lower case letters.");
  expect(readdirSync(there)).toEqual(["a.txt"]);
});

test("--json gives the numbers as data", async () => {
  const { here, there } = place("json");
  put(join(here, "a.txt"), "abc");
  const answer = await rig.alr("--json", "push", rig.address, here, join(there, "copy"));
  expect(JSON.parse(answer.out)).toMatchObject({
    exitCode: 0, error: null, data: { files: 1, folders: 1, bytes: 3, skipped: 0 } });
});

test("wrong arguments print the usage", async () => {
  for (const args of [
    ["push"], ["push", "t", "a"], ["push", "t", "a", "b", "c"], ["push", "t", "a", "b", "--executable"], ["push", "t", "", "b"],
    ["pull", "t", "a"], ["pull", "t", "a", "b", "--executable", "x"],
  ]) {
    const answer = await rig.alr(...args);
    expect(answer.code).toBe(ERROR);
    expect(answer.err).toStartWith(`usage: alr ${args[0]} <target>`);
  }
});
