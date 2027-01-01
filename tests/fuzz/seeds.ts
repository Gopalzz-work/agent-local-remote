// Writes the first inputs of the fuzz tests to inputs/<name>/seed-*. The other files there are inputs that found a
// defect. Start it again after a change of a format: bun tests/fuzz/seeds.ts
import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";

type Part = number | string | number[] | Uint8Array;
const bytes = (...parts: Part[]) =>
  Buffer.concat(parts.map((part) =>
    typeof part === "number" ? Buffer.from([part]) : typeof part === "string" ? Buffer.from(part) : Buffer.from(part)));
const u16 = (value: number) => [value >> 8, value & 255];
const u32 = (value: number) => [...u16(value >>> 16), ...u16(value & 65535)];
const u64 = (value: number) => [...u32(Math.floor(value / 2 ** 32)), ...u32(value >>> 0)];
const sized = (value: Part) => bytes(u16(bytes(value).length), value);
const field = (tag: number, value: Part) => bytes(tag, sized(value));

function save(test: string, name: string, ...parts: Part[]) {
  const folder = join(import.meta.dir, "inputs", test);
  mkdirSync(folder, { recursive: true });
  writeFileSync(join(folder, `seed-${name}`), bytes(...parts));
}

/** One command. See world.h. */
const command = (kind: number, number = 0, ...data: Part[]) => bytes(kind, number, sized(bytes(...data)));
/** The program sees these commands at the same time. */
const together = (...commands: Uint8Array[]) =>
  bytes(...commands.map((one, i) => (i < commands.length - 1 ? bytes(one[0]! + 128, one.subarray(1)) : one)));
const packet = (type: number, stream: number, content: Part = [], flags = 0, channel = 0, full = 0) =>
  bytes(1, type, flags, channel, u32(stream), u32(bytes(content).length), u32(full || bytes(content).length), content);
const hello = packet(1, 0, bytes(1, 1, 0, 0, "0.1.0"));
/** 64 times "a", as LZ4. */
const lz4 = bytes(0x1f, "a", [1, 0], 39, 0x50, "aaaaa");

// link: the options, then parts with their size.
const parts = (options: number, all: Uint8Array) => {
  const out: Part[] = [options];
  for (let at = 0; at < all.length; at += 256) out.push(Math.ceil(Math.min(256, all.length - at) / 8) - 1, all.subarray(at, at + 256));
  return bytes(...out);
};
const stream = bytes(hello, packet(2, 1, [0, 1]), packet(3, 1, "data", 0, 1), packet(3, 1, lz4, 1, 2, 64), packet(8, 0), packet(4, 1));
save("link", "accepts", parts(2, stream));
save("link", "accepts-full", parts(10, bytes(stream, packet(2, 2, [0, 1]), packet(7, 2))));
save("link", "opens", parts(3, bytes(hello, packet(3, 1, "data"), packet(3, 1, lz4, 1, 0, 64), packet(5, 1, u32(18)), packet(6, 1, bytes(u32(0), u32(7), "text")), packet(9, 0))));
save("link", "lz4", 4, u16(64), lz4);

// login
const nonce = "abcdefghijklmnopqrstuvwxyz012345";
save("login", "ask", 0, `p=tls-exporter,,n=alr,r=${nonce}`);
save("login", "answer", 1, `c=${"A".repeat(64)},r=${nonce}${nonce},p=${"A".repeat(43)}=`);
save("login", "challenge", 3, `${nonce},s=c3Nzc3Nzc3Nzc3Nzc3Nzcw==,i=600000`);
save("login", "signature", 4, `v=${"A".repeat(43)}=`);
save("login", "answer-changed", 6, 150, "x");
save("login", "answer-correct", 6);
save("login", "signature-changed", 7, 9, "x");
save("login", "base64", 5, "c3Nzc3Nzc3Nzc3Nzc3Nzcw==");

// tls: the options, then commands.
const moves = bytes(command(0), command(0), command(0), command(0));
for (const [name, options] of [["target", 4], ["controller", 5], ["target-login", 2], ["controller-login", 3], ["target-unknown", 0]] as const) {
  save("tls", name, options, moves, command(2, 0, options & 2 ? bytes(1, 0, sized("text")) : bytes(hello, packet(2, 1, [0, 1]))), command(3, 60));
}
save("tls", "changed", 4, command(0, 0, u16(40), 1), command(0));
save("tls", "bytes", 0, command(1, 0, [22, 3, 1, 0, 5, 1, 0, 0, 1, 3]));

// target
const root = "/dev/shm/alr-fuzz-000000/w";
const known = 0x11;
const [CONNECT, BYTES, PACKET, REQUEST, DATA, END, CANCEL, CLOSE, STUCK, TIME, ASK, ANSWER, LOGIN] = Array(13).keys() as Iterable<number>;
const request = (operation: number, ...content: Part[]) => command(REQUEST!, 0, u16(operation), ...content);
const start = command(CONNECT!, 0, known);
const end = command(END!);
const data = (channel: number, ...content: Part[]) => command(DATA!, 0, channel, ...content);
const run = bytes(field(1, "make"), field(5, "A=b"), field(4, "/"));
const file = (kind: number, name: string) => bytes(kind, sized(bytes(u32(0o644), name)));
const targets: Record<string, Part[]> = {
  ping: [request(1), data(1, "data"), end],
  run: [request(10, run), data(0, "in"), end],
  // The second part of the input arrives after the time limit. The holder here does not make a Job.
  "run-limit": [request(10, field(1, "make"), field(6, "1")), data(0, "in"), command(TIME!, 8), data(0, "in"), end],
  "run-two": [request(10, run), request(10, run), end, command(CANCEL!)],
  exec: [request(10, field(2, "ls"), field(2, "-l"))],
  read: [request(16, u32(1), u32(0), root + "/a")],
  "read-wide": [request(16, u32(2), u32(2), root + "/u")],
  write: [request(17, root + "/new/x"), data(0, "text"), end],
  edit: [request(18, 1, 16, "0000000000000000", root + "/a"), data(1, "alpha"), data(2, "omega"), end],
  "job-start": [request(20, 2, "pc", run)],
  "job-list": [request(21)],
  "job-read": [request(22, u32(7), 0, u64(0)), request(22, u32(7), 1, u64(12))],
  "job-wait": [request(23, u32(7), u32(9)), command(TIME!, 1)],
  "job-send": [request(24, u32(7), 1), data(0, "in"), end],
  "job-stop": [request(25, u32(7))],
  list: [request(32, root)],
  find: [request(33, sized("**/*.{c,h}"), root)],
  search: [request(34, 1, sized("ALPHA"), sized("[a-z]"), root)],
  move: [request(35, 1, sized(root + "/a"), root + "/b")],
  delete: [request(36, 1, root + "/d")],
  introduce: [request(44, "pc")],
  controllers: [request(45)],
  "remove-controller": [command(CONNECT!, 0, 0x12), request(46, Array(32).fill(0xa2))],
  "remove-controller-jobs": [command(CONNECT!, 0, 0x12), request(46, [...Array(32).fill(0xa2), 1])],
  "set-password": [request(47, u32(600000), Array(80).fill(1))],
  leave: [request(48)],
  "leave-jobs": [request(48, [1])],
  put: [request(50, root + "/copy"), data(0, bytes(1, sized(bytes(u32(0o755)))), file(2, "f")), data(1, "text"), data(0, bytes(4, sized(u64(4))), bytes(3, 0, 0)), end],
  get: [request(51, root)],
  "system-info": [request(60)],
  processes: [request(61)],
  "stop-process": [request(62, u32(7))],
  "stop-process-wrong": [request(62, u32(0)), request(62, u32(2 ** 31))],
  services: [request(63)],
  service: [request(64, 1, "alr-test"), request(64, 2, "alr-test"), request(64, 3, "alr-test")],
  "service-wrong": [request(64, 4, "alr-test"), request(64, 1), request(64, 1, "a\0b")],
  update: [request(70, "900.0.0"), data(0, u64(4), Array(32).fill(1), u64(2), Array(32).fill(2)), data(0, "abcdef"), end],
  compression: [request(80, 0), request(80)],
  packet: [command(PACKET!, 0, 2, 0, 0, 1, 0, 0, 0, 1), command(PACKET!, 0, 3, 1, 1, 1, u16(64), lz4), command(CANCEL!)],
  bytes: [command(BYTES!, 0, packet(2, 1, [0, 1])), command(CLOSE!)],
  slow: [command(STUCK!), request(51, root), command(TIME!, 40), command(TIME!, 80)],
};
for (const [name, commands] of Object.entries(targets)) save("target", name, start, ...commands);
save("target", "unknown", command(CONNECT!, 0, 0x13), request(16, u32(1), u32(0), root + "/a"));
save("target", "login", command(CONNECT!, 0, 0x80), command(ASK!), command(ANSWER!), command(CONNECT!, 0, 0x10), request(1), end);
save("target", "login-wrong", command(CONNECT!, 0, 0x80), command(ASK!), command(ANSWER!, 0, 150, "x"));
save("target", "login-bytes", command(CONNECT!, 0, 0x80), command(LOGIN!, 0, 1, `p=tls-exporter,,n=alr,r=${nonce}`));

// broker
const open = (operation: number, target: number, ...content: Part[]) => command(3, 0, u16(operation), target, ...content);
const online = bytes(command(0), open(1, 1), command(9, 0, known));
const answer = (type: number, stream: number, content: Part, channel = 0) => command(11, 0, type, 0, channel, stream, 0, 0, content);
save("broker", "request", online, command(4, 0, 1, "data"), answer(3, 2, "back"), command(5), answer(6, 2, bytes(u32(0), u32(3))));
save("broker", "cancel", online, command(6), answer(6, 2, bytes(u32(5), u32(0), "text")), command(12));
save("broker", "unknown", command(0), open(1, 1), command(9, 0, 0x13));
save("broker", "name", command(0), open(1, 4), command(9, 0, known), command(5), answer(6, 2, bytes(u32(0), u32(0))));
save("broker", "different", command(0), open(1, 1), command(9, 0, 0x12));
save("broker", "leave", command(0), open(48, 1), command(9, 0, known), answer(6, 2, bytes(u32(0), u32(0))));
save("broker", "bad-operation", command(0), command(1, 0, packet(2, 1, bytes(u16(0x8001), 0)), packet(2, 2, bytes(u16(1), 5, "a"))));
save("broker", "update", command(0), open(1, 1), command(9, 0, 1), answer(1, 0, bytes(1, 1, 0, 0, "0.0.1")),
  answer(3, 2, "linux-x64", 1), answer(5, 2, u32(100)), answer(3, 2, [1], 2), answer(6, 2, bytes(u32(0), u32(0))), command(12), command(14, 4),
  command(9, 0, known));
// The end of one connection and the start of another one, together with a last result.
save("broker", "result-and-end", command(0), open(1, 2), open(1, 1), command(9, 1, known), together(
  command(9, 0, 1), command(11, 0, bytes(1, 0, 0, 0, 0, 0), bytes(1, 1, 0, 0, "0.0.1")),
  command(11, 1, bytes(6, 0, 0, 2, 0, 0), bytes(u32(0), u32(0))), command(12, 1)),
  command(11, 0, bytes(6, 0, 0, 2, 0, 0), bytes(u32(1), u32(0), "no")));
save("broker", "slow", online, command(13), command(4, 0, 1, "data"), command(14, 40), command(8), command(7));
