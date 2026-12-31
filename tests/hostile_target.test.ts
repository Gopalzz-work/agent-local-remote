// A Target that sends wrong names, control characters and escape codes. tests/hostile_target.c sends the answers.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { program, Rig } from "./rig";

const FAILED = 1;
/** U+009B is the 8-bit form of ESC [. */
const CLEAR = "\u009b2J";
const TITLE = "\x1b]0;title\x07";

let rig: Rig;
let hostile: Bun.Subprocess<"ignore", "pipe", "inherit">;
beforeEach(async () => {
  rig = await Rig.start();
  await rig.stopTarget();
  // It has the key of the correct Target Tool.
  hostile = Bun.spawn([program("hostile_target"), rig.target, join(rig.root, "answer")], {
    stdin: "ignore", stdout: "pipe", stderr: "inherit",
  });
  const { value } = await hostile.stdout.getReader().read();
  rig.port = Number(new TextDecoder().decode(value));
});
afterEach(async () => {
  hostile.kill();
  await hostile.exited;
  await rig.stop();
});

function answer({ channel = 1, status = 0, text = "", data = "" as string | Uint8Array }) {
  const bytes = Buffer.from(text);
  writeFileSync(join(rig.root, "answer"), Buffer.concat([Buffer.from([channel, status, bytes.length >> 8, bytes.length & 0xff]), bytes, Buffer.from(data as string)]));
}
const alr = (command: string, ...args: string[]) => rig.alr(command, rig.address, ...args);
const sized = (...parts: (string | Uint8Array | number[])[]) => {
  const content = Buffer.concat(parts.map((part) => Buffer.from(part as string)));
  return Buffer.concat([Buffer.from([content.length >> 8, content.length & 0xff]), content]);
};

test("an error text stays on its line and has no control characters", async () => {
  answer({ status: FAILED, text: "one\nerror: two" + TITLE + CLEAR });
  const text = "one error: two?]0;title??2J";
  expect(await alr("read", "/x")).toEqual({ code: 255, out: "", err: "error: " + text + "\n" });
  const script = await rig.alrInput("await read('/x')", "script", rig.address);
  expect(script.err).toStartWith("error: " + text + "\n");
  expect(JSON.parse((await rig.alr("--json", "read", rig.address, "/x")).out).error).toBe(text);
});

test("names and notes in lists have no control characters", async () => {
  const name = Buffer.concat([Buffer.from("\u00e9\u03a9" + CLEAR + TITLE + "\n"), Buffer.from([0x9b]), Buffer.from("end")]);
  const safe = "\u00e9\u03a9?2J?]0;title???end";
  answer({ channel: 0, data: sized([1], name), text: "some" + CLEAR });
  expect(await alr("find", "/x", "*")).toEqual({ code: 0, out: safe + "\n", err: "note: some?2J\n" });
  answer({ channel: 0, data: sized([1], new Uint8Array(16), name) });
  expect((await alr("list", "/x")).out).toBe("kind\tbytes\tmodified\tname\nfile\t0\t1970-01-01T00:00:00Z\t" + safe + "\n");
  // The line itself is the content of a file, so it stays.
  answer({ channel: 0, data: sized([0, 0, 0, 0, 7, 0, name.length], name, TITLE) });
  expect((await alr("search", "/x", "text")).out).toBe(safe + ":7:" + TITLE + "\n");
});

test("a table keeps its lines and fields, also if a character comes in two packets", async () => {
  const start = "id\tname\n1\t";
  // A packet has 16384 bytes. The first one ends in the middle of U+009B, the second one in the middle of an emoji.
  const first = start + "a".repeat(16383 - start.length) + CLEAR;
  const data = first + "b".repeat(32768 - 2 - Buffer.byteLength(first)) + "\u{1f600}" + TITLE + "\n";
  answer({ data });
  const result = await rig.alr("--full", "ps", rig.address);
  expect(result.out).toBe(data.replace("\u009b", "?").replace("\x1b", "?").replace("\x07", "?"));
});

test("a Target cannot change the JSON object of info and service", async () => {
  answer({ data: 'name\tvalue\nhost\tpc"\nx":1},"exitCode":7,"error":"no","y":{"z\t1\na\x01\t2\nhost\tother\nprocessors\t4\n\n' });
  const info = await rig.alr("--json", "info", rig.address);
  expect(info.code).toBe(0);
  expect(JSON.parse(info.out)).toMatchObject({ exitCode: 0, error: null });
  expect(info.out).toContain('"error":null,"data":{"host":"pc\\"","processors":4},"stdout"');
  answer({ data: 'name\tx":1},"exitCode":7,"y":{"z\tprocess\nssh\t1\t22\n' });
  const service = await rig.alr("--json", "service", rig.address, "start", "ssh");
  expect(service.out).toStartWith('{"exitCode":0,"error":null,"data":{"name":"ssh","process":22},"stdout"');
});

test("a Target cannot change the JSON object of a list", async () => {
  const json = async (command: string, ...args: string[]) => JSON.parse((await rig.alr("--json", command, rig.address, ...args)).out).data;
  answer({ data: 'id\tid\tx":1}]\tname\tparent\n1\t2\t3\ta"}],"b":[{' + CLEAR + "\t-5\n\n9\t9\t9\t9\t9\n" });
  const row = { id: 1, parent: null, user: null, memory_bytes: null, cpu_seconds: null, name: 'a"}],"b":[{?2J', command: null };
  expect(await json("ps")).toEqual({ processes: [row] });
  // The last line has no end, and the second one has no fields.
  answer({ data: "id\tname\n\t\n7\tend" });
  expect((await json("ps")).processes).toMatchObject([{ id: null, name: "" }, { id: 7, name: "end" }]);
  answer({ data: "id\n" + "1".repeat(40_000) + "\n3\n" });
  expect((await json("ps")).processes).toMatchObject([{ id: null }, { id: 3 }]);
  answer({ status: FAILED, text: "no", data: "id\n4\n" });
  const failed = JSON.parse((await rig.alr("--json", "ps", rig.address)).out);
  expect(failed).toMatchObject({ exitCode: 255, error: "no", data: { processes: [{ id: 4 }] } });
  answer({ channel: 0, data: sized([1], '"a' + TITLE) });
  expect((await json("find", "/x", "*")).entries).toEqual([{ kind: "file", path: '"a?]0;title?' }]);
  answer({ channel: 0, data: sized([0, 0, 0, 0, 7, 0, 1], "p", TITLE) });
  expect((await json("search", "/x", "text")).matches).toEqual([{ path: "p", line: 7, text: TITLE, cutStart: false, cutEnd: false }]);
});

test("the names of Controllers and the commands of Jobs have no control characters", async () => {
  answer({ channel: 0, data: Buffer.concat([Buffer.alloc(33), Buffer.from([0, 0]), Buffer.from("pc\nx\ty" + CLEAR)]) });
  expect((await alr("controllers")).out.split("\n")[1]).toBe("pc?x?y?2J\t0000000000000000\t-\t-\tno");
  const field = (tag: number, value: Uint8Array | string) => Buffer.concat([Buffer.from([tag]), sized(value)]);
  const number = (value: number) => Buffer.from([0, 0, 0, 0, 0, 0, 0, value]);
  answer({ channel: 0, data: Buffer.concat([field(1, number(5)), field(2, number(1)), field(4, number(9)), field(5, "make\nall" + CLEAR + TITLE), field(8, number(1))]) });
  expect((await rig.alr("job", "list", rig.address)).out).toBe("5  runs  9 s  this Controller  make all?2J?]0;title?\n");
});

test("the output of a command and the content of a file do not change", async () => {
  const data = "a\0" + TITLE + CLEAR + "\r\n";
  answer({ data });
  expect(await alr("run", "x")).toEqual({ code: 0, out: data, err: "" });
  answer({ channel: 2, data });
  expect(await alr("run", "x")).toEqual({ code: 0, out: "", err: data });
  answer({ channel: 0, data });
  expect((await alr("read", "/x")).out).toBe(data);
  answer({ data });
  const json = (await rig.alr("--json", "run", rig.address, "x")).out;
  expect(JSON.parse(json).stdout).toBe(data);
  expect(json).toMatch(/^[ -~]*\n$/);
});
