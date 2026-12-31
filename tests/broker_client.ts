// A small Broker client in JavaScript. It proves that Bun can use the local connection and the packets.
export const Type = { hello: 1, open: 2, data: 3, end: 4, window: 5, result: 6, cancel: 7, ping: 8, pong: 9 };
export const Operation = { ping: 1, stopBroker: 0x8001 };
export type Packet = { type: number; channel: number; stream: number; content: Uint8Array };

type Header = { version?: number; flags?: number; channel?: number; stream?: number; size?: number; fullSize?: number };

export function packet(type: number, content = new Uint8Array(), header: Header = {}) {
  const bytes = new Uint8Array(16 + content.length);
  const view = new DataView(bytes.buffer);
  bytes.set([header.version ?? 1, type, header.flags ?? 0, header.channel ?? 0]);
  view.setUint32(4, header.stream ?? 0);
  view.setUint32(8, header.size ?? content.length);
  view.setUint32(12, header.fullSize ?? header.size ?? content.length);
  bytes.set(content, 16);
  return bytes;
}

export const hello = () => packet(Type.hello, new Uint8Array([1, 0, 0, 0]));

export function open(stream: number, operation: number, target: string, argument = new Uint8Array()) {
  const name = new TextEncoder().encode(target);
  return packet(
    Type.open, new Uint8Array([operation >> 8, operation & 0xff, name.length, ...name, ...argument]), { stream });
}

export function result(packet: Packet) {
  const view = new DataView(packet.content.buffer, packet.content.byteOffset);
  return { status: view.getUint32(0), code: view.getUint32(4), text: new TextDecoder().decode(packet.content.subarray(8)) };
}

export class Client {
  closed = false;
  #packets: Packet[] = [];
  #input = Buffer.alloc(0);
  #output: Uint8Array[] = [];
  #wake = () => {};
  #socket!: Bun.Socket;

  static async connect(endpoint: string) {
    const client = new Client();
    client.#socket = await Bun.connect({
      unix: endpoint,
      socket: {
        data: (_, bytes) => client.#receive(bytes),
        drain: () => client.#flush(),
        close: () => client.#end(),
        error: () => client.#end(),
      },
    });
    return client;
  }

  send(...packets: Uint8Array[]) {
    this.#output.push(...packets);
    this.#flush();
  }

  /** The next packet that <wanted> accepts. The others stay. undefined: the Broker closed the connection. */
  async next(wanted: (packet: Packet) => boolean = () => true, limit = 20_000): Promise<Packet | undefined> {
    const end = Date.now() + limit;
    for (;;) {
      const index = this.#packets.findIndex(wanted);
      if (index >= 0) return this.#packets.splice(index, 1)[0];
      if (this.closed) return undefined;
      if (Date.now() > end) throw new Error("No packet came in time.");
      await Promise.race([new Promise<void>((done) => (this.#wake = done)), Bun.sleep(100)]);
    }
  }

  close() {
    this.#socket.end();
  }

  #flush() {
    while (this.#output[0]) {
      const sent = Math.max(0, this.#socket.write(this.#output[0]));
      if (sent < this.#output[0].length) {
        this.#output[0] = this.#output[0].subarray(sent);
        return;
      }
      this.#output.shift();
    }
  }

  #end() {
    this.closed = true;
    this.#wake();
  }

  #receive(bytes: Uint8Array) {
    this.#input = Buffer.concat([this.#input, bytes]);
    while (this.#input.length >= 16) {
      const size = this.#input.readUInt32BE(8);
      if (this.#input.length < 16 + size) break;
      this.#packets.push({
        type: this.#input[1], channel: this.#input[3], stream: this.#input.readUInt32BE(4),
        content: new Uint8Array(this.#input.subarray(16, 16 + size)),
      });
      this.#input = this.#input.subarray(16 + size);
    }
    this.#wake();
  }
}
