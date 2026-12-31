import { afterAll, beforeAll, beforeEach, expect, test } from "bun:test";
import {
  chmodSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, symlinkSync, utimesSync, writeFileSync,
} from "node:fs";
import { dirname, join } from "node:path";
import { $ } from "bun";
import { Rig } from "./rig";

const ERROR = 255;
const windows = process.platform === "win32";

let rig: Rig;
let folder: string;
beforeAll(async () => void (rig = await Rig.start()));
afterAll(() => rig.stop());
// Each test has its own folder. Its name has a space and a character that is not ASCII.
beforeEach(() => void (folder = mkdtempSync(join(rig.root, "folder \u03a9-"))));

function put(name: string, content: string | Uint8Array = "") {
  const path = join(folder, name);
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, content);
  return path;
}
/** A link to a folder. Windows permits a junction for each user. */
const link = (to: string, name: string) => symlinkSync(to, join(folder, name), "junction");
const alr = (command: string, ...more: string[]) => rig.alr("--full", command, rig.address, ...more);
const find = (pattern: string, path = folder) => alr("find", path, pattern);
const search = (text: string, ...more: string[]) => alr("search", folder, text, ...more);
const lines = (text: string) => text.split("\n").slice(0, -1).sort();

test("list prints kind, size, time and name of each entry", async () => {
  utimesSync(put("a \u65e5.txt", "12345"), 951_782_400, 951_782_400); // 2000-02-29
  mkdirSync(join(folder, "sub"));
  put("sub/not here");
  link(join(folder, "sub"), "link");
  const result = await alr("list", folder);
  expect(result).toMatchObject({ code: 0, err: "" });
  const [header, ...rest] = result.out.trimEnd().split("\n");
  expect(header).toBe("kind\tbytes\tmodified\tname");
  expect(rest.map((line) => line.replace(/\t20[2-9][^\t]*Z\t/, "\ttime\t")).sort()).toEqual([
    "file\t5\t2000-02-29T00:00:00Z\ta \u65e5.txt", "folder\t-\ttime\tsub", "link\t-\ttime\tlink",
  ]);
});

const data = async (command: string, ...more: string[]) =>
  JSON.parse((await rig.alr("--json", command, rig.address, folder, ...more)).out).data;
test("--json gives each entry and each found line as an object", async () => {
  utimesSync(put("a \u65e5.txt", "one\n\tneedle \"x\"\n"), 951_782_400, 951_782_400);
  put("sub/b.txt", "z".repeat(9000) + "needle\n");
  const time = expect.stringMatching(/^20\d\d-\d\d-\d\dT\d\d:\d\d:\d\dZ$/);
  const byName = (rows: { name?: string; path?: string }[]) => rows.toSorted((a, b) => (a.name ?? a.path)! < (b.name ?? b.path)! ? -1 : 1);
  const list = await data("list");
  expect({ ...list, entries: byName(list.entries) }).toEqual({ count: 2, entries: [
    { kind: "file", bytes: 16, modified: "2000-02-29T00:00:00Z", name: "a \u65e5.txt" }, { kind: "folder", bytes: null, modified: time, name: "sub" }] });
  const found = await data("find", "*");
  expect({ ...found, entries: byName(found.entries) }).toEqual({ count: 3, entries: [
    { kind: "file", path: "a \u65e5.txt" }, { kind: "folder", path: "sub" }, { kind: "file", path: "sub/b.txt" }] });
  const search = await data("search", "needle");
  expect({ ...search, matches: byName(search.matches) }).toEqual({ count: 2, matches: [
    { path: "a \u65e5.txt", line: 2, text: "\tneedle \"x\"", cutStart: false, cutEnd: false },
    { path: "sub/b.txt", line: 1, text: expect.stringMatching(/^z+needle$/), cutStart: true, cutEnd: false }] });
  expect(await data("find", "*.none")).toEqual({ count: 0, entries: [] });
});

test("a long list is complete in the JSON object, also if the text is cut", async () => {
  const names = Array.from({ length: 1000 }, (_, i) => `${i} ${"x".repeat(60)}`);
  for (const name of names) put(name);
  const answer = JSON.parse((await rig.alr("--json", "find", rig.address, folder, "*")).out);
  expect(answer.stdoutCut).toBeTrue();
  expect(answer.data.entries.map((row: { path: string }) => row.path).sort()).toEqual(names.toSorted());
});

test("list opens the folder of a link, and tells what is wrong with a path", async () => {
  put("sub/x");
  link(join(folder, "sub"), "link");
  expect((await alr("list", join(folder, "link"))).out).toContain("\tx\n");
  expect(await alr("list", put("file"))).toMatchObject({ code: ERROR, err: "error: The path is not a folder.\n" });
  expect(await alr("list", join(folder, "no"))).toMatchObject({
    code: ERROR, err: "error: The file or its folder does not exist.\n" });
  expect((await alr("list", "sub")).err).toContain("must be a full path");
});

test("a folder with many entries is complete", async () => {
  const names = Array.from({ length: 3000 }, (_, i) => `file number ${i} with a long name ${"x".repeat(60)}`);
  for (const name of names) put(name);
  expect(lines((await find("*")).out)).toEqual(names.toSorted());
});

test("find uses patterns", async () => {
  for (const name of ["a.c", "b.h", "[x].c", "src/c.c", "src/deep/d.c", "src/deep/e.txt", "other/src/f.c"]) put(name);
  const cases: Record<string, string[]> = {
    "*.c": ["[x].c", "a.c", "other/src/f.c", "src/c.c", "src/deep/d.c"],
    "?.h": ["b.h"],
    "*.{h,txt}": ["b.h", "src/deep/e.txt"],
    "{a,{b,c}}.{c,h}": ["a.c", "b.h", "src/c.c"],
    "[a-b].*": ["a.c", "b.h"],
    "[!a].?": ["b.h", "other/src/f.c", "src/c.c", "src/deep/d.c"],
    "[[]x].c": ["[x].c"],
    "src/*.c": ["src/c.c"],
    "src/**/*.c": ["src/c.c", "src/deep/d.c"],
    "**/src/*.c": ["other/src/f.c", "src/c.c"],
    "**/deep/**": ["src/deep/d.c", "src/deep/e.txt"],
    "deep": ["src/deep/"],
    "*e*": ["other/", "src/deep/", "src/deep/e.txt"],
  };
  for (const [pattern, expected] of Object.entries(cases)) {
    expect({ pattern, found: lines((await find(pattern)).out) }).toEqual({ pattern, found: expected });
  }
  expect(await find("*.none")).toEqual({ code: 0, out: "", err: "nothing found\n" });
  expect((await find("*.C")).out === "").toBe(!windows);
  expect((await find("/etc/*")).code).toBe(ERROR);
  if (windows) expect(lines((await find("src\\*.c")).out)).toEqual(["src/c.c"]);
});

test("search prints the file, the line number and the line", async () => {
  put("a.txt", "one\ntwo needle\r\nthree\nneedle needle");
  put("sub/b.c", "\u03a9 needle \u03a9\n");
  put("sub/c.c", "NEEDLE\n");
  const all = await search("needle");
  expect(all).toMatchObject({ code: 0, err: "" });
  expect(lines(all.out)).toEqual(["a.txt:2:two needle", "a.txt:4:needle needle", "sub/b.c:1:\u03a9 needle \u03a9"]);
  expect(lines((await search("needle", "--files", "*.c")).out)).toEqual(["sub/b.c:1:\u03a9 needle \u03a9"]);
  expect(lines((await search("Needle", "--ignore-case", "--files", "sub/*")).out)).toEqual([
    "sub/b.c:1:\u03a9 needle \u03a9", "sub/c.c:1:NEEDLE"]);
  expect((await alr("search", join(folder, "a.txt"), "two")).out).toBe("a.txt:2:two needle\n");
  expect(await search("n.edle")).toEqual({ code: 0, out: "", err: "nothing found\n" });
  expect((await search("a\nb")).code).toBe(ERROR);
  expect((await search("")).code).toBe(ERROR);
});

test("search finds text where blocks meet, in long lines and in UTF-16", async () => {
  // The text is at each place around the block size and the size of the line memory.
  for (const size of [8192, 16384, 24576]) {
    for (let i = -8; i <= 1; i++) put(`short/${size + i}`, "x\n".repeat((size + i) >> 1) + "y".repeat(i & 1) + "needle\n");
    for (let i = -8; i <= 1; i++) put(`long/${size + i}`, "z".repeat(size + i) + "needle" + "z".repeat(50_000) + "\nneedle\n");
  }
  put("utf16", Buffer.from("\ufeffa\r\nneedle \u{1f600}\r\n", "utf16le"));
  put("binary", "needle\0");
  const found = lines((await search("needle")).out);
  expect(found.filter((line) => line.startsWith("short/")).length).toBe(30);
  const long = found.filter((line) => line.startsWith("long/"));
  expect(long.filter((line) => /^long\/\d+:1:\.\.\.z*needlez*\.\.\.$/.test(line)).length).toBe(30);
  expect(long.filter((line) => /^long\/\d+:2:needle$/.test(line)).length).toBe(30);
  expect(long.length).toBe(60);
  expect(Math.max(...long.map((line) => line.length))).toBeLessThan(600);
  expect(found.filter((line) => !/^(short|long)/.test(line))).toEqual(["utf16:2:needle \u{1f600}"]);
});

test("find and search do not follow links, so a link loop has no effect", async () => {
  put("sub/a.txt", "needle\n");
  link(folder, "sub/loop");
  link(join(folder, "sub"), "other");
  expect(lines((await find("*")).out)).toEqual(["other", "sub/", "sub/a.txt", "sub/loop"]);
  expect((await search("needle")).out).toBe("sub/a.txt:1:needle\n");
});

test("the depth of a search has a limit, and the result tells it", async () => {
  const deep = (count: number) => Array.from({ length: count }, () => "d").join("/");
  put(`${deep(63)}/in.txt`, "needle\n");
  put(`${deep(64)}/out.txt`, "needle\n");
  const result = await search("needle");
  expect(result.out).toBe(`${deep(63)}/in.txt:1:needle\n`);
  expect(result).toMatchObject({ code: 0, err: `note: 1 files or folders were not read. The first one: ` +
    `The folder has too many folders in each other.: ${deep(64)}\n` });
  // A folder that is too deep for a delete stays, and so do the folders above it.
  const deleted = await alr("delete", join(folder, "d"), "--folder");
  expect(deleted.code).toBe(ERROR);
  expect(existsSync(join(folder, deep(64), "out.txt"))).toBe(true);
});

test("move renames files and folders, and replaces a file only with the option", async () => {
  const a = put("a", "a");
  const b = put("b", "b");
  put("sub/x", "x");
  expect(await alr("move", a, join(folder, "c"))).toEqual({ code: 0, out: "moved\n", err: "" });
  expect(readFileSync(join(folder, "c"), "utf8")).toBe("a");
  expect(await alr("move", join(folder, "c"), b)).toMatchObject({ code: ERROR, err: "error: The new path exists.\n" });
  expect(readFileSync(b, "utf8")).toBe("b");
  expect((await alr("move", join(folder, "c"), b, "--replace")).code).toBe(0);
  expect(readFileSync(b, "utf8")).toBe("a");
  expect((await alr("move", join(folder, "sub"), join(folder, "new"))).code).toBe(0);
  expect(readFileSync(join(folder, "new", "x"), "utf8")).toBe("x");
  expect((await alr("move", b, join(folder, "new"), "--replace")).err).toBe("error: The new path exists.\n");
  expect((await alr("move", join(folder, "new"), join(folder, "new", "in"))).err).toBe(
    "error: A folder cannot move into itself.\n");
  expect((await alr("move", join(folder, "no"), join(folder, "no2"))).code).toBe(ERROR);
  expect(readdirSync(folder).sort()).toEqual(["b", "new"]);
});

test("move changes a link and not its folder", async () => {
  put("sub/x");
  link(join(folder, "sub"), "link");
  expect((await alr("move", join(folder, "link"), join(folder, "link2"))).code).toBe(0);
  expect(readdirSync(folder).sort()).toEqual(["link2", "sub"]);
});

test("delete removes a file, and a folder only with the option", async () => {
  const file = put("file");
  put("sub/deep/er/x");
  put("sub/y");
  mkdirSync(join(folder, "sub", "empty"));
  chmodSync(join(folder, "sub", "y"), 0o444);
  expect(await alr("delete", file)).toEqual({ code: 0, out: "deleted 1\n", err: "" });
  const refused = await alr("delete", join(folder, "sub"));
  expect(refused).toMatchObject({
    code: ERROR, err: "error: The path is a folder. The option --folder deletes it with everything in it.\n" });
  expect(existsSync(join(folder, "sub", "deep", "er", "x"))).toBe(true);
  expect((await alr("delete", join(folder, "sub"), "--folder")).out).toBe("deleted 6\n");
  expect(readdirSync(folder)).toEqual([]);
  expect((await alr("delete", file)).code).toBe(ERROR);
});

test("delete removes links and never the files behind them", async () => {
  const outside = mkdtempSync(join(rig.root, "outside-"));
  writeFileSync(join(outside, "keep"), "keep");
  put("sub/x");
  link(outside, "sub/link");
  link(folder, "sub/loop");
  link(outside, "alone");
  // A link needs no option. A separator at the end does not change its meaning.
  expect((await alr("delete", join(folder, "alone") + (windows ? "\\" : "/"))).out).toBe("deleted 1\n");
  expect((await alr("delete", join(folder, "sub"), "--folder")).out).toBe("deleted 4\n");
  expect(readdirSync(folder)).toEqual([]);
  expect(readFileSync(join(outside, "keep"), "utf8")).toBe("keep");
});

test("delete refuses a path without a name", async () => {
  // None of these paths can delete something, also if the check fails: they have no option --folder.
  for (const path of windows ? ["C:\\", "\\\\?\\C:\\"] : ["/", "//", "/tmp/..", "/tmp/."]) {
    expect((await alr("delete", path)).err).toBe("error: The path is not correct, or it is too long.\n");
  }
});

test("a large folder is deleted, and other commands work at the same time", async () => {
  for (let i = 0; i < 40; i++) for (let j = 0; j < 50; j++) put(`many/${i}/${j}`);
  const deletion = alr("delete", join(folder, "many"), "--folder");
  expect((await alr("ping")).code).toBe(0);
  expect((await deletion).out).toBe("deleted 2041\n");
});

test("more searches than places all finish", async () => {
  for (let i = 0; i < 300; i++) put(`${i % 7}/${i}`, "text\n".repeat(100) + "needle\n");
  const results = await Promise.all(Array.from({ length: 20 }, () => search("needle")));
  for (const result of results) expect(lines(result.out).length).toBe(300);
});

test.if(windows)("delete reports a file that another program uses, and deletes the rest", async () => {
  put("sub/a");
  const used = put("sub/deep/used");
  put("sub/z/b");
  // FileShare None.
  const holder = Bun.spawn(["powershell", "-NoProfile", "-Command",
    `$f = [IO.File]::Open('${used}', 'Open', 'Read', 'None'); 'ready'; [Console]::In.ReadLine(); $f.Close()`],
    { stdin: "pipe", stdout: "pipe" });
  const reader = holder.stdout.getReader();
  await reader.read();
  const result = await alr("delete", join(folder, "sub"), "--folder");
  expect(result).toMatchObject({ code: ERROR, err: "error: 1 files or folders were not deleted, and 3 were. " +
    "The first one: Another program uses the file.: sub/deep/used\n" });
  expect(readdirSync(join(folder, "sub"))).toEqual(["deep"]);
  expect(await search("x")).toMatchObject({ code: 0, err: expect.stringContaining("1 files or folders were not read") });
  holder.stdin.end();
  await holder.exited;
});

test.if(!windows)("special Linux names and files are correct", async () => {
  put("line\nend");
  await $`mkfifo ${join(folder, "pipe")}`;
  expect(lines((await alr("list", folder)).out).map((line) => line.replace(/\t[^\t]*Z\t/, "\ttime\t"))).toEqual([
    "file\t0\ttime\tline?end", "kind\tbytes\tmodified\tname", "special\t-\ttime\tpipe"]);
  expect((await search("x")).err).toBe("nothing found\n");
  expect((await alr("delete", folder, "--folder")).out).toBe("deleted 3\n");
});
