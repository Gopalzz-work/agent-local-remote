// Jobs. The packets are in src/common/job.h, and the fields in src/common/fields.h.
import { hostname } from "node:os";
import { number32, request, type Request } from "./broker";
import { chunksOf } from "./command";
import { AlrError, callSite, checkOptions, traced } from "./errors";
import { logged } from "./log";
import type { AlrData, AlrJob, AlrJobInfo } from "./alr";

const Operation = { start: 20, list: 21, read: 22, wait: 23, send: 24, stop: 25 } as const;
const Tag = { number: 1, state: 2, code: 3, seconds: 4, command: 5, name: 6, id: 7, own: 8, position: 9, notPossible: 11 } as const;
const Channel = { record: 0, stdout: 1, stderr: 2, gap: 3 } as const;
const states = ["unknown", "runs", "ended", "stopped", "lost"] as const;
const MAX_WAIT_SECONDS = 4_000_000;

/** notPossible: 0, or why a command cannot become a Job now. */
type JobRecord = AlrJobInfo & { position: number; notPossible: number };

export function readRecord(data: Uint8Array): JobRecord {
  const bytes = Buffer.from(data);
  const fields = new Map<number, Buffer>();
  for (let at = 0; at + 3 <= bytes.length;) {
    const size = bytes.readUInt16BE(at + 1);
    fields.set(bytes.readUInt8(at), bytes.subarray(at + 3, at + 3 + size));
    at += 3 + size;
  }
  const number = (tag: number) => {
    const value = fields.get(tag);
    return value?.length === 8 ? Number(value.readBigUInt64BE()) : 0;
  };
  const text = (tag: number) => fields.get(tag)?.toString("utf8") ?? "";
  const state = states[number(Tag.state)] ?? "unknown";
  return {
    number: number(Tag.number), state, exitCode: state === "ended" || state === "stopped" ? number(Tag.code) : null,
    seconds: number(Tag.seconds), command: text(Tag.command), controller: text(Tag.name) || null, own: number(Tag.own) === 1,
    position: number(Tag.position), notPossible: number(Tag.notPossible),
  };
}

const infoOf = ({ position: _, notPossible: __, ...info }: JobRecord): AlrJobInfo => info;

export function makeJobs(target: string) {
  const run = (site: string, command: string, options: Omit<Request, "target">, code?: (code: number) => number) =>
    traced(site, () => logged(target, command, () => request({ target, ...options }), (result) => code?.(result.code) ?? 0));

  /** Runs an operation that sends the record of the Job as its last packet. */
  async function withRecord(
    site: string, command: string, options: Omit<Request, "target">, onData?: Request["onData"], returnsCode = false,
  ) {
    let record: JobRecord | undefined;
    await run(site, command, {
      ...options,
      onData: (channel, data) => {
        if (channel === Channel.record) record = readRecord(data);
        else return onData?.(channel, data);
      },
    }, returnsCode ? (code) => code : undefined);
    if (!record) throw new AlrError("The Target did not send the state of the Job.");
    return record;
  }

  function job(number: number): AlrJob {
    if (!Number.isInteger(number) || number < 1 || number > 0xffffffff) throw new TypeError("The number of a Job is not correct.");
    const id = number32(number);
    return {
      number,
      async read(options = {}) {
        checkOptions("read of a Job", options, ["from", "follow"]);
        const from = options.from ?? 0;
        const follow = options.follow ?? false;
        const position = Buffer.alloc(8);
        position.writeBigUInt64BE(BigInt(from));
        const parts: { stdout: Uint8Array[]; stderr: Uint8Array[] } = { stdout: [], stderr: [] };
        const record = await withRecord(callSite(), "job read", {
          operation: Operation.read, arguments: Buffer.concat([id, Buffer.from([follow ? 1 : 0]), position]), waits: follow,
        }, (channel, data) => {
          if (channel === Channel.gap) {
            const missing = Buffer.from(data).readBigUInt64BE();
            parts.stdout.push(Buffer.from("\n[alr: About " + missing + " bytes of the output are missing here.]\n"));
          } else (channel === Channel.stderr ? parts.stderr : parts.stdout).push(data);
        }, follow);
        return {
          ...infoOf(record), position: record.position,
          stdout: Buffer.concat(parts.stdout).toString("utf8"), stderr: Buffer.concat(parts.stderr).toString("utf8"),
        };
      },
      async wait(options = {}) {
        checkOptions("wait", options, ["limit"]);
        const limit = options.limit ?? 0;
        if (!(limit >= 0 && limit <= MAX_WAIT_SECONDS)) throw new TypeError("The limit is a number of seconds.");
        const record = await withRecord(callSite(), "job wait", {
          operation: Operation.wait, arguments: Buffer.concat([id, number32(Math.ceil(limit * 1000))]), waits: true,
        }, undefined, true);
        if (record.state === "lost") {
          throw new AlrError("Job " + number + " did not end normally, so it has no exit code. The Target was possibly restarted.");
        }
        return infoOf(record);
      },
      async send(data: AlrData, options = {}) {
        checkOptions("send", options, ["end"]);
        await run(callSite(), "job send", {
          operation: Operation.send, arguments: Buffer.concat([id, Buffer.from([options.end ? 1 : 0])]), input: chunksOf(data),
        });
      },
      async stop() {
        return infoOf(await withRecord(callSite(), "job stop", { operation: Operation.stop, arguments: id }));
      },
    };
  }

  return {
    job,
    async startJob(fields: Uint8Array) {
      const name = Buffer.from(hostname()).subarray(0, 127);
      const { code } = await logged(target, "job start", () => request({
        target, operation: Operation.start, arguments: Buffer.concat([Buffer.from([name.length]), name, fields]),
      }));
      return job(code);
    },
    async jobs() {
      const records: AlrJobInfo[] = [];
      await run(callSite(), "job list", {
        operation: Operation.list, onData: (_, data) => void records.push(infoOf(readRecord(data))),
      });
      return records;
    },
  };
}
