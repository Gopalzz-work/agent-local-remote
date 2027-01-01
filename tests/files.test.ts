import { afterAll, beforeAll, expect, test } from "bun:test";
import {
  chmodSync, existsSync, mkdirSync, readdirSync, readFileSync, renameSync, statSync, symlinkSync, writeFileSync,
} from "node:fs";
import { join } from "node:path";
import { $ } from "bun";
import { program, Rig, unfinished } from "./rig";

// Each error of alr itself.
const ERROR = 255;

// The tests use one Target. Each test has its own files.
let rig: Rig;
let folder: string;
beforeAll(async () => {
  rig = await Rig.start();
  folder = join(rig.root, "files");
  mkdirSync(folder);
});
afterAll(() => rig.stop());

function put(name: string, content: string | Uint8Array) {
  const path = join(folder, name);
  writeFileSync(path, content);
  return path;
}
/** The temporary files of the Target Tool. */
const rest = (path = folder) => unfinished(path);
const windows = process.platform === "win32";
const read = (path: string, ...more: string[]) => rig.alr("--full", "read", rig.address, path, ...more);

test("read prints the file, its version and its number of lines", async () => {
  // The version is the start of the SHA-256 of "abc\n".
  const path = put("abc.txt", "abc\n");
  expect(await read(path)).toEqual({ code: 0, out: "abc\n", err: "version edeaaff3f1774ad2, 1 lines\n" });
});

test("read prints a range of lines", async () => {
  const path = put("lines.txt", "one\ntwo\nthree\nfour");
  expect((await read(path, "--lines", "2-3")).out).toBe("two\nthree\n");
  expect((await read(path, "--lines", "3-")).out).toBe("three\nfour");
  expect((await read(path, "--lines", "1")).out).toBe("one\n");
  const after = await read(path, "--lines", "5-9");
  expect(after).toMatchObject({ code: 0, out: "" });
  expect(after.err).toEndWith(", 4 lines\n");
  for (const range of ["0", "3-2", "x", "-3", "1-2-3"]) expect((await read(path, "--lines", range)).code).toBe(ERROR);
});

test("a range of a large file is correct, also where blocks meet", async () => {
  const lines = Array.from({ length: 60_000 }, (_, i) => `line ${i + 1} \u03a9\r\n`);
  const path = put("blocks.txt", lines.join(""));
  expect((await read(path)).out).toBe(lines.join(""));
  expect((await read(path, "--lines", "1000-50000")).out).toBe(lines.slice(999, 50_000).join(""));
});

test("a file larger than 16 MB can be read, but it has no version", async () => {
  const path = put("large.txt", "0123456789abcde\n".repeat(1024 * 1024) + "end\n");
  const result = await read(path, "--lines", "1048577-");
  expect(result).toEqual({
    code: 0, out: "end\n", err: "no version: the file is larger than 16 MB, so alr cannot edit it\n",
  });
});

test("a UTF-16 file is read as UTF-8", async () => {
  const text = "first \u03a9\r\nsecond \u{1f600}\r\n".repeat(3000);
  const little = Buffer.from("\ufeff" + text, "utf16le");
  expect((await read(put("le.txt", little))).out).toBe(text);
  expect((await read(put("be.txt", Buffer.from(little).swap16()))).out).toBe(text);
  const damaged = Buffer.concat([Buffer.from("\ufeffa\ud800b\udc00", "utf16le"), Buffer.from("c")]);
  expect((await read(put("damaged.txt", damaged))).out).toBe("a\ufffdb\ufffd\ufffd");
});

test("a process for the files that is stopped by force leaves no temporary file and no change", async () => {
  const own = join(folder, "stopped");
  mkdirSync(own);
  writeFileSync(join(own, "old.txt"), "old\n");
  for (const name of ["old.txt", "new.txt"]) {
    const child = rig.open("write", rig.address, join(own, name));
    child.stdin.write("x".repeat(1_000_000));
    await child.stdin.flush();
    for (let i = 0; i < 100 && rest(own).length === 0; i++) await Bun.sleep(50);
    expect(rest(own)).toHaveLength(1);
    process.kill((await rig.filesProcess())!, "SIGKILL");
    child.stdin.end();
    const err = await new Response(child.stderr).text();
    expect({ code: await child.exited, err }).toEqual({
      code: ERROR, err: "error: The process for the files of the Target ended before the result.\n" });
    expect(readdirSync(own)).toEqual(["old.txt"]);
    expect(readFileSync(join(own, "old.txt"), "utf8")).toBe("old\n");
  }
});

// With --root, such a link would lead root to a folder of the system. Windows keeps the name of the temporary file.
test.skipIf(windows)("a folder that becomes a link during a write does not lead the write to another folder", async () => {
  const other = join(folder, "other");
  mkdirSync(other);
  writeFileSync(join(other, "old.txt"), "other\n");
  for (const name of ["old.txt", "new.txt"]) {
    const own = join(folder, "changed " + name);
    mkdirSync(own);
    writeFileSync(join(own, "old.txt"), "old\n");
    const child = rig.open("write", rig.address, join(own, name));
    child.stdin.write("x".repeat(500_000));
    await child.stdin.flush();
    for (let i = 0; i < 100 && rest(own).length === 0; i++) await Bun.sleep(50);
    expect(rest(own)).toHaveLength(1);
    renameSync(own, own + " moved");
    symlinkSync(other, own);
    child.stdin.end();
    const err = await new Response(child.stderr).text();
    expect({ code: await child.exited, err }).toEqual({ code: 0, err: "" });
    expect(readdirSync(other)).toEqual(["old.txt"]);
    expect(readFileSync(join(other, "old.txt"), "utf8")).toBe("other\n");
    // The file is in the folder that had the path at the start.
    expect(readFileSync(join(own + " moved", name), "utf8")).toHaveLength(500_000);
    expect(rest(own + " moved")).toEqual([]);
  }
});

test("a wrong path gives a clear error", async () => {
  expect(await read(join(folder, "missing.txt"))).toEqual({
    code: ERROR, out: "", err: "error: The file or its folder does not exist.\n" });
  expect((await read(folder)).err).toBe("error: The path is a folder.\n");
  expect((await read("files/abc.txt")).err).toBe("error: The path of the file must be a full path.\n");
  const device = windows ? "C:\\NUL" : "/dev/null";
  expect((await read(device)).err).toMatch(/^error: The (path is not a normal file|file or its folder does not exist)[.]\n$/);
});

test("write makes a file and the folders above it", async () => {
  const path = join(folder, "new folder", "\u65e5\u672c \u03a9", "a b.txt");
  expect(await rig.alrInput("abc\n", "write", rig.address, path)).toEqual({
    code: 0, out: "wrote 4 bytes, version edeaaff3f1774ad2\n", err: "" });
  expect(readFileSync(path, "utf8")).toBe("abc\n");
  expect((await read(path)).out).toBe("abc\n");
});

test("write replaces a file with exactly the same bytes", async () => {
  const path = put("bytes.bin", "old");
  const bytes = new Uint8Array(3_000_001).map((_, i) => (i * 7 + (i >> 8)) & 0xff);
  expect((await rig.alrInput(bytes, "write", rig.address, path)).code).toBe(0);
  expect(Buffer.compare(readFileSync(path), bytes)).toBe(0);
  expect((await rig.alrInput("", "write", rig.address, path)).code).toBe(0);
  expect(statSync(path).size).toBe(0);
  expect(rest()).toEqual([]);
});

test("a stopped write leaves the old file complete and no temporary file", async () => {
  const path = put("stopped.txt", "old content\n");
  const child = Bun.spawn([program("alr"), "write", rig.address, path], {
    env: { ...process.env, ...rig.env }, stdin: "pipe", stdout: "ignore", stderr: "ignore",
  });
  child.stdin.write("x".repeat(500_000));
  await child.stdin.flush();
  for (let i = 0; i < 100 && rest().length === 0; i++) await Bun.sleep(50);
  expect(rest()).toHaveLength(1);
  expect(readFileSync(path, "utf8")).toBe("old content\n");
  child.kill();
  await child.exited;
  for (let i = 0; i < 100 && rest().length > 0; i++) await Bun.sleep(50);
  expect(rest()).toEqual([]);
  expect(readFileSync(path, "utf8")).toBe("old content\n");
});

test("a write that the system does not permit gives a clear error and leaves the old file", async () => {
  const path = put("read-only.txt", "old\n");
  chmodSync(path, 0o444);
  const denied = await rig.alrInput("new\n", "write", rig.address, path);
  // root can write each file.
  if (windows || process.getuid!() !== 0) {
    expect(denied).toEqual({ code: ERROR, out: "", err: "error: The system does not permit this access to the file.\n" });
    expect(readFileSync(path, "utf8")).toBe("old\n");
  }
  chmodSync(path, 0o644);
  expect((await rig.alrInput("new\n", "write", rig.address, folder)).err).toBe("error: The path is a folder.\n");
  expect(rest()).toEqual([]);
});

test("a write through a link keeps the link", async () => {
  const path = put("real.txt", "old\n");
  const link = join(folder, "link.txt");
  try {
    symlinkSync(path, link, "file");
  } catch (error) {
    if (windows) return; // Windows permits links only to administrators and in developer mode.
    throw error;
  }
  expect((await rig.alrInput("new\n", "write", rig.address, link)).code).toBe(0);
  expect(readFileSync(path, "utf8")).toBe("new\n");
  expect((await rig.alrInput("again\n", "write", rig.address, path)).code).toBe(0);
  expect(readFileSync(link, "utf8")).toBe("again\n");
});

const share = () => folder.replace(/^([A-Za-z]):/, "\\\\localhost\\$1$");
test.skipIf(!windows)("a path of a network share works", async () => {
  const path = put("share.txt", "abc\n");
  if (!existsSync(share())) return; // Only administrators have this share.
  const remote = join(share(), "share.txt");
  expect((await read(remote)).out).toBe("abc\n");
  expect((await rig.alrInput("new\n", "write", rig.address, remote)).err).toBe("");
  expect(readFileSync(path, "utf8")).toBe("new\n");
});

test("a path longer than 260 characters works", async () => {
  const part = "long folder \u03a9 ".repeat(5).trim();
  const path = join(folder, part, part, part, part, part, "file.txt");
  expect(path.length).toBeGreaterThan(350);
  expect((await rig.alrInput("abc\n", "write", rig.address, path)).code).toBe(0);
  expect((await read(path)).out).toBe("abc\n");
  expect((await rig.alrInput("again\n", "write", rig.address, path)).code).toBe(0);
  expect((await read(path)).out).toBe("again\n");
  expect(existsSync(path)).toBe(true);
});

const version = async (path: string) => /version ([0-9a-f]{16}),/.exec((await read(path)).err)![1];
const edit = (path: string, ...more: string[]) => rig.alr("edit", rig.address, path, ...more);
/** Reads the file, edits it and returns its new content. */
async function change(path: string, old: string, text: string, ...more: string[]) {
  const result = await edit(path, "--version", await version(path), "--old", old, "--new", text, ...more);
  expect(result.err).toBe("");
  return readFileSync(path);
}

test("edit replaces exact text and gives the version for the next edit", async () => {
  const path = put("edit me \u65e5\u672c.txt", "one\ntwo \u03a9\nthree\n");
  const first = await edit(path, "--version", await version(path), "--old", "two \u03a9", "--new", "2 \u{1f600}");
  expect(first).toMatchObject({ code: 0, err: "" });
  expect(readFileSync(path, "utf8")).toBe("one\n2 \u{1f600}\nthree\n");
  const next = /^replaced 1, version ([0-9a-f]{16})\n$/.exec(first.out)![1];
  expect(next).toBe(await version(path));
  expect((await edit(path, "--version", next, "--old", "one\n", "--new", "")).code).toBe(0);
  expect(readFileSync(path, "utf8")).toBe("2 \u{1f600}\nthree\n");
});

test("edit fails if the text is missing or occurs more than once", async () => {
  const path = put("count.txt", "aXbXc aaa\n");
  const now = await version(path);
  const attempt = async (old: string) => {
    const result = await edit(path, "--version", now, "--old", old, "--new", "-");
    expect(result).toMatchObject({ code: ERROR, out: "" });
    return result.err;
  };
  expect(await attempt("x")).toBe("error: The old text is not in the file.\n");
  const twice = "error: The old text is in the file 2 times. Add more text around it, or replace all.\n";
  expect(await attempt("X")).toBe(twice);
  // These two places overlap.
  expect(await attempt("aa")).toBe(twice);
  expect(await attempt("-")).toBe("error: The old text and the new text are the same.\n");
  expect(await attempt("")).toBe("error: The old text is empty.\n");
  expect(readFileSync(path, "utf8")).toBe("aXbXc aaa\n");
  expect((await change(path, "X", "YY", "--all")).toString()).toBe("aYYbYYc aaa\n");
});

test("edit fails if the file changed after the read", async () => {
  const path = put("changed.txt", "one two\n");
  const old = await version(path);
  writeFileSync(path, "one two \n");
  expect(await edit(path, "--version", old, "--old", "one", "--new", "1")).toEqual({
    code: ERROR, out: "", err: "error: The file changed after it was read. Read it again.\n" });
  expect(readFileSync(path, "utf8")).toBe("one two \n");
  expect((await edit(path, "--old", "one", "--new", "1")).err).toBe(
    "error: An edit needs the version of the file. Read the file to get it.\n");
});

test("only one of many edits from the same version works", async () => {
  const path = put("race.txt", "start\n" + "x".repeat(1_000_000));
  const old = await version(path);
  const results = await Promise.all(Array.from({ length: 8 }, (_, i) =>
    edit(path, "--version", old, "--old", "start", "--new", `agent ${i}`)));
  expect(results.filter((result) => result.code === 0)).toHaveLength(1);
  const winner = results.findIndex((result) => result.code === 0);
  expect(readFileSync(path, "utf8")).toBe(`agent ${winner}\n` + "x".repeat(1_000_000));
  expect(rest()).toEqual([]);
});

test("an edit keeps the line ends of the file", async () => {
  const windowsFile = put("crlf.txt", "a\r\nb\r\nc\r\n");
  expect((await change(windowsFile, "a\nb", "1\n2\n3")).toString()).toBe("1\r\n2\r\n3\r\nc\r\n");
  expect((await change(windowsFile, "c", "4\n5")).toString()).toBe("1\r\n2\r\n3\r\n4\r\n5\r\n");
  const linuxFile = put("lf.txt", "a\nb\n");
  expect((await change(linuxFile, "a\r\nb", "1\r\n2")).toString()).toBe("1\n2\n");
  // A file with both kinds: the new text gets the line ends of its place.
  const mixed = put("mixed.txt", "a\nb\r\nc\nd");
  expect((await change(mixed, "b\nc", "B\nC\nC")).toString()).toBe("a\nB\r\nC\r\nC\nd");
  expect((await change(mixed, "d", "d\ne")).toString()).toBe("a\nB\r\nC\r\nC\nd\ne");
});

test("an edit keeps the encoding of the file", async () => {
  const mark = put("bom.txt", "\ufeffone \u03a9\n");
  expect((await change(mark, "one", "1")).toString()).toBe("\ufeff1 \u03a9\n");
  const text = "\ufeffone \u03a9\r\ntwo \u{1f600}\r\n";
  const changed = "\ufeffone \u65e5\r\n\u{1f601}\r\n";
  const little = put("utf16le.txt", Buffer.from(text, "utf16le"));
  expect((await change(little, "\u03a9\ntwo \u{1f600}", "\u65e5\n\u{1f601}")).toString("utf16le")).toBe(changed);
  const big = put("utf16be.txt", Buffer.from(text, "utf16le").swap16());
  expect((await change(big, "\u03a9\ntwo \u{1f600}", "\u65e5\n\u{1f601}")).swap16().toString("utf16le")).toBe(changed);

  // Windows-1252: 0xe9 is e with an acute accent.
  const old = put("latin.txt", Buffer.from("caf\u00e9 one\n", "latin1"));
  expect((await change(old, "one", "two")).toString("latin1")).toBe("caf\u00e9 two\n");
  const wrong = await edit(old, "--version", await version(old), "--old", "two", "--new", "\u00e9");
  expect(wrong.err).toBe("error: The text has characters that do not fit the encoding of the file.\n");
  expect(readFileSync(old, "latin1")).toBe("caf\u00e9 two\n");
});

test("the texts of an edit can come from files on the Controller", async () => {
  const path = put("large-edit.txt", "start\n" + "old line\n".repeat(7000) + "end\n");
  const old = put("old text.txt", "old line\n".repeat(7000));
  const text = put("new text.txt", "\"new\" $line \\\n".repeat(4000));
  const result = await edit(path, "--version", await version(path), "--old-file", old, "--new-file", text);
  expect(result).toMatchObject({ code: 0, err: "" });
  expect(readFileSync(path, "utf8")).toBe("start\n" + "\"new\" $line \\\n".repeat(4000) + "end\n");
  const large = put("too large.txt", "x".repeat(131_073));
  expect((await edit(path, "--version", "0".repeat(16), "--old-file", large, "--new", "")).err).toBe(
    "error: The old text and the new text are together larger than 128 KB.\n");
});

test("a file of 16 MB can be edited, and a larger one gives a clear error", async () => {
  const limit = 16 * 1024 * 1024;
  const path = put("16 MB.txt", "x".repeat(limit - 4) + "\nend");
  const now = await version(path);
  expect((await edit(path, "--version", now, "--old", "end", "--new", "last")).err).toBe(
    "error: The new file would be larger than 16 MB.\n");
  expect((await change(path, "end", "END")).subarray(-5).toString()).toBe("x\nEND");
  writeFileSync(path, "x".repeat(limit + 1));
  for (const more of [[], ["--version", now]]) {
    expect(await edit(path, ...more, "--old", "x", "--new", "y")).toEqual({
      code: ERROR, out: "", err: "error: The file is larger than 16 MB, so alr cannot edit it.\n" });
  }
  expect(statSync(path).size).toBe(limit + 1);
});

test("text that almost occurs very often does not stop the Target Tool", async () => {
  const path = put("slow.txt", "a".repeat(8_000_000));
  const old = put("slow old.txt", "a".repeat(100_000) + "b");
  const now = await version(path);
  const start = Date.now();
  expect((await edit(path, "--version", now, "--old-file", old, "--new", "")).err).toBe(
    "error: The old text is not in the file.\n");
  expect(Date.now() - start).toBeLessThan(5000);
});

test.skipIf(windows)("write and edit keep the Linux permissions", async () => {
  const path = put("script.sh", "#!/bin/sh\necho one\n");
  chmodSync(path, 0o4751);
  await change(path, "one", "two");
  expect(statSync(path).mode & 0o7777).toBe(0o4751);
  expect((await rig.alrInput("new", "write", rig.address, path)).code).toBe(0);
  expect(statSync(path).mode & 0o7777).toBe(0o4751);
});

test.skipIf(windows || !Bun.which("setfacl"))("write and edit keep the Linux access list", async () => {
  const path = put("list.txt", "one\n");
  await $`setfacl -m u:65534:rw,g:65534:r ${path}`.quiet();
  const list = () => $`getfacl -cpn ${path}`.text();
  const before = await list();
  expect(before).toContain("user:65534:rw-");
  await change(path, "one", "two");
  expect(await list()).toBe(before);
});

test.skipIf(!windows)("write and edit keep the Windows access list and attributes", async () => {
  const path = put("rights.txt", "one\n");
  // Users (S-1-5-32-545) get a right that the folder does not give.
  await $`icacls ${path} /grant ${"*S-1-5-32-545:(RX,WA)"}`.quiet();
  await $`attrib +h ${path}`.quiet();
  const state = async () => (await $`icacls ${path}`.text()) + (await $`attrib ${path}`.text());
  const before = await state();
  await change(path, "one", "two");
  expect(await state()).toBe(before);
  expect((await rig.alrInput("new", "write", rig.address, path)).code).toBe(0);
  expect(await state()).toBe(before);
  // The list has no rights from the folder.
  await $`icacls ${path} /inheritance:d`.quiet();
  const own = await state();
  expect(own).not.toBe(before);
  await change(path, "new", "last");
  expect(await state()).toBe(own);
});

test.skipIf(!windows)("a file that another program uses gives a clear error and stays", async () => {
  const path = put("in use.txt", "old\n");
  const command = `$f = [IO.File]::Open('${path}', 'Open', 'Read', 'ReadWrite'); 'open'; Start-Sleep 60`;
  const child = Bun.spawn(["powershell.exe", "-NoProfile", "-Command", command], { stdout: "pipe", stderr: "ignore" });
  for await (const part of child.stdout) if (new TextDecoder().decode(part).includes("open")) break;
  const result = await rig.alrInput("new\n", "write", rig.address, path);
  child.kill();
  await child.exited;
  expect(result).toEqual({ code: ERROR, out: "", err: "error: Another program uses the file.\n" });
  expect(readFileSync(path, "utf8")).toBe("old\n");
  expect(rest()).toEqual([]);
});

test("wrong arguments of the file commands print the usage", async () => {
  for (const args of [
    ["read"], ["write", "t"], ["edit", "t", "p"], ["edit", "t", "p", "--old", "a"],
    ["edit", "t", "p", "--old", "a", "--old-file", "b", "--new", "c"], ["edit", "t", "p", "--old", "a", "--new"],
    ["edit", "t", "p", "--old", "a", "--new", "b", "--wrong"],
  ]) {
    const result = await rig.alr(...args);
    expect(result.code).toBe(ERROR);
    expect(result.err).toStartWith(`usage: alr ${args[0]} <target>`);
  }
});

test("--json gives the version and the numbers as data", async () => {
  const path = put("json \u03a9.txt", "one\ntwo\n");
  const json = (result: { out: string }) => JSON.parse(result.out);
  const first = json(await rig.alr("--json", "read", rig.address, path, "--lines", "2"));
  const now = await version(path);
  expect(first).toMatchObject({ exitCode: 0, error: null, data: { version: now, lines: 2 }, stdout: "two\n" });
  const second = json(await rig.alr(
    "--json", "edit", rig.address, path, "--version", now, "--old", "one", "--new", "1"));
  expect(second).toMatchObject({ exitCode: 0, error: null, data: { version: await version(path), replacements: 1 } });
  const third = json(await rig.alrInput("abc\n", "--json", "write", rig.address, path));
  expect(third).toMatchObject({ exitCode: 0, error: null, data: { version: "edeaaff3f1774ad2", bytes: 4 } });
  const failed = json(await rig.alr("--json", "edit", rig.address, path, "--version", now, "--old", "a", "--new", "b"));
  expect(failed).toMatchObject({ exitCode: 255, error: "The file changed after it was read. Read it again.", data: {} });
});

test("a text file of an edit that is missing gives a clear error", async () => {
  const missing = join(folder, "no text.txt");
  expect(await edit(join(folder, "x"), "--version", "0".repeat(16), "--old-file", missing, "--new", "")).toEqual({
    code: ERROR, out: "", err: `error: The file or its folder does not exist. This is a file on this PC: ${missing}\n` });
});
