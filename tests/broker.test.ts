import { afterEach, beforeEach, expect, test } from "bun:test";
import { Client, hello, open, Operation, packet, result, Type } from "./broker_client";
import { Rig } from "./rig";

// Bun talks to the Broker directly here, with a named pipe on Windows and a socket on Linux.
let rig: Rig;
let client: Client;
beforeEach(async () => {
  rig = await Rig.start();
  await rig.alr("ping", rig.address);
  client = await Client.connect(rig.endpoint);
});
afterEach(async () => {
  client.close();
  await rig.stop();
});

const isResult = (stream: number) => (packet: { type: number; stream: number }) =>
  packet.type === Type.result && packet.stream === stream;

async function ping(on: Client, stream: number) {
  on.send(open(stream, Operation.ping, rig.address), packet(Type.end, undefined, { stream }));
  const answer = await on.next(isResult(stream));
  return answer && result(answer);
}
const good = { status: 0, code: 0, text: "" };

test("Bun sends a request to the Broker and gets the result", async () => {
  client.send(hello());
  expect((await client.next())?.type).toBe(Type.hello);
  expect(await ping(client, 1)).toEqual(good);
});

test("data comes back with its channel", async () => {
  const content = new TextEncoder().encode("h\u00e9llo");
  client.send(hello(), open(1, Operation.ping, rig.address), packet(Type.data, content, { stream: 1, channel: 7 }));
  const answer = await client.next((packet) => packet.type === Type.data);
  expect(answer).toEqual({ type: Type.data, channel: 7, stream: 1, content });
});

test("a stream that nobody reads does not stop the other streams", async () => {
  client.send(hello(), open(1, Operation.ping, rig.address));
  // The opener can send 128 KB, and this client gives no credit back.
  const block = new Uint8Array(16384);
  for (let i = 0; i < 7; i++) client.send(packet(Type.data, block, { stream: 1 }));
  for (let stream = 2; stream < 6; stream++) expect(await ping(client, stream)).toEqual(good);
});

test("a canceled request ends, and the connection continues", async () => {
  client.send(hello(), open(1, Operation.ping, rig.address));
  expect(await ping(client, 2)).toEqual(good);
  client.send(packet(Type.cancel, undefined, { stream: 1 }));
  expect(result((await client.next(isResult(1)))!).status).toBe(5);
  expect(await ping(client, 3)).toEqual(good);
});

test("one request more than the limit gets a clear error", async () => {
  client.send(hello());
  for (let stream = 1; stream <= 33; stream++) client.send(open(stream, Operation.ping, rig.address));
  const answer = await client.next((packet) => packet.type === Type.result);
  expect(answer?.stream).toBe(33);
  expect(result(answer!)).toEqual({ status: 4, code: 0, text: "Too many requests run at the same time." });
});

test("unknown operations get a clear error", async () => {
  client.send(hello(), open(1, 999, rig.address), open(2, 999, ""));
  expect(result((await client.next(isResult(1)))!).status).toBe(3);
  expect(result((await client.next(isResult(2)))!).status).toBe(3);
});

const wrong: [string, Uint8Array[]][] = [
  ["another version", [hello(), packet(Type.end, undefined, { version: 2, stream: 1 })]],
  ["no HELLO", [packet(Type.ping)]],
  ["two HELLO packets", [hello(), hello()]],
  ["an unknown type", [hello(), packet(99)]],
  ["a content of 4 GB", [hello(), packet(Type.data, undefined, { stream: 1, size: 0xffffffff })]],
  ["a content over the block size", [hello(), packet(Type.data, new Uint8Array(16385), { stream: 1 })]],
  ["an OPEN with no operation", [hello(), packet(Type.open, new Uint8Array(1), { stream: 1 })]],
  ["two different sizes", [hello(), packet(Type.data, new Uint8Array(8), { stream: 1, fullSize: 9 })]],
  ["a decompressed size over the block size",
    [hello(), packet(Type.data, new Uint8Array(8), { stream: 1, flags: 1, fullSize: 16385 })]],
  ["an unknown flag", [hello(), packet(Type.data, new Uint8Array(8), { stream: 1, flags: 2 })]],
  ["a compressed OPEN", [hello(), packet(Type.open, new Uint8Array(8), { stream: 1, flags: 1, fullSize: 9 })]],
  ["data for a stream that was never open", [hello(), packet(Type.data, new Uint8Array(8), { stream: 5 })]],
  ["a RESULT for the Broker", [hello(), packet(Type.result, new Uint8Array(8), { stream: 1 })]],
];
test.each(wrong)("the Broker closes a connection that sends %s", async (_, packets) => {
  client.send(...packets);
  expect(await client.next((packet) => packet.type !== Type.hello)).toBeUndefined();
  const other = await Client.connect(rig.endpoint);
  other.send(hello());
  expect(await ping(other, 1)).toEqual(good);
  other.close();
});

test("the Broker closes a connection that sends more than its credit", async () => {
  client.send(hello(), open(1, Operation.ping, rig.address));
  for (let i = 0; i < 64; i++) client.send(packet(Type.data, new Uint8Array(16384), { stream: 1 }));
  expect(await client.next((packet) => packet.type === Type.result)).toBeUndefined();
});

test("a request with a wrong Target length gets a clear error", async () => {
  client.send(hello(), packet(Type.open, new Uint8Array([0, 1, 200, 65]), { stream: 1 }));
  expect(result((await client.next(isResult(1)))!).status).toBe(2);
});
