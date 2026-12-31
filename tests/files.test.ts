import { afterAll, beforeAll, expect, test } from "bun:test";
import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Rig } from "./rig";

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
  const device = process.platform === "win32" ? "C:\\NUL" : "/dev/null";
  expect((await read(device)).err).toMatch(/^error: The (path is not a normal file|file or its folder does not exist)[.]\n$/);
});
