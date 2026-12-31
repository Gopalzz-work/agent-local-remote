import { afterAll, beforeAll, expect, test } from "bun:test";
import {
  chmodSync, existsSync, mkdirSync, readdirSync, readFileSync, statSync, symlinkSync, writeFileSync,
} from "node:fs";
import { join } from "node:path";
import { program, Rig } from "./rig";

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
const rest = (path = folder) => readdirSync(path).filter((name) => name.startsWith(".alr-"));
const windows = process.platform === "win32";
const read = (path: string, ...more: string[]) => rig.alr("read", rig.address, path, ...more);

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
  for (const range of ["0", "3-2", "x", "-3", "1-2-3"]) expect((await read(path, "--lines", range)).code).toBe(2);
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

test("a wrong path gives a clear error", async () => {
  expect(await read(join(folder, "missing.txt"))).toEqual({
    code: 1, out: "", err: "error: The file or its folder does not exist.\n" });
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
    expect(denied).toEqual({ code: 1, out: "", err: "error: The system does not permit this access to the file.\n" });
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
