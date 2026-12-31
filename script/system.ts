// System data, processes and services. The packets and the tables are in src/common/system.h. The Target sends the
// same text as for "alr info", "alr ps" and "alr services".
import { number32, request } from "./broker";
import { AlrError, callSite, traced } from "./errors";
import { logged } from "./log";
import type { AlrProcess, AlrService, AlrServiceControl, AlrSystemInfo } from "./alr";

const Operation = { info: 60, processes: 61, stopProcess: 62, services: 63, service: 64 } as const;
const Action = { start: 1, stop: 2, restart: 3 } as const;
const MAX_PROCESS_ID = 0x7fffffff;
const MAX_NAME_BYTES = 256;

const systems = ["windows", "linux"] as const;
const architectures = ["x64", "arm64"] as const;
const states = ["running", "finished", "stopped", "starting", "stopping", "paused", "failed"] as const;
const starts = ["automatic", "manual", "disabled"] as const;

/** One line of a table. "-" is a value that is not known. */
class Row {
  readonly #fields: Map<string, string>;
  constructor(names: readonly string[], values: readonly string[]) {
    this.#fields = new Map(names.map((name, i) => [name, values[i] ?? "-"]));
  }
  text(name: string) {
    const value = this.#fields.get(name) ?? "-";
    return value === "-" ? null : value;
  }
  number(name: string) {
    const value = this.text(name);
    return value !== null && /^\d+$/.test(value) ? Number(value) : null;
  }
  /** A newer Target Tool can have a word that this version does not know. */
  word<T extends string>(name: string, known: readonly T[]) {
    const value = this.text(name);
    return known.find((one) => one === value) ?? null;
  }
}

/** An empty line is between two tables, and the first line of each one has the names of the fields. */
function readTables(text: string) {
  return text.replace(/\n$/, "").split("\n\n").map((table) => {
    const [names = [], ...lines] = table.split("\n").map((line) => line.split("\t"));
    return lines.map((values) => new Row(names, values));
  });
}

const processOf = (row: Row): AlrProcess => ({
  id: row.number("id") ?? 0, parent: row.number("parent") ?? 0, user: row.text("user"),
  memoryBytes: row.number("memory_bytes"), cpuSeconds: row.number("cpu_seconds"),
  name: row.text("name") ?? "", command: row.text("command"),
});

const serviceOf = (row: Row): AlrService => ({
  name: row.text("name") ?? "", state: row.word("state", states) ?? "unknown", start: row.word("start", starts),
  process: row.number("process"), title: row.text("title"),
});

function infoOf(tables: Row[][]): AlrSystemInfo {
  const [facts = [], disks = [], addresses = []] = tables;
  const one = new Row(facts.map((row) => row.text("name") ?? ""), facts.map((row) => row.text("value") ?? "-"));
  return {
    host: one.text("host"), system: one.word("system", systems) ?? "other", version: one.text("version"),
    architecture: one.word("architecture", architectures) ?? "other", processor: one.text("processor"),
    processors: one.number("processors"), memoryBytes: one.number("memory_bytes"),
    memoryFreeBytes: one.number("memory_free_bytes"), uptimeSeconds: one.number("uptime_seconds"),
    disks: disks.map((row) => ({
      path: row.text("path") ?? "", type: row.text("type"), sizeBytes: row.number("size_bytes"), freeBytes: row.number("free_bytes"),
    })),
    addresses: addresses.map((row) => ({ network: row.text("network") ?? "", address: row.text("address") ?? "" })),
  };
}

export function makeSystem(target: string) {
  /** <command> is the name of the CLI command, for the log. */
  const ask = (command: string, operation: number, content: Uint8Array = new Uint8Array()) =>
    logged(target, command, async () => {
      const parts: Uint8Array[] = [];
      await request({ target, operation, arguments: content, onData: (_, data) => void parts.push(data) });
      return Buffer.concat(parts).toString("utf8");
    });

  function service(name: string): AlrServiceControl {
    if (typeof name !== "string" || name === "") throw new TypeError("service needs the name of a service.");
    const bytes = Buffer.from(name);
    if (bytes.length > MAX_NAME_BYTES || name.includes("\0")) throw new TypeError("The name of the service is not correct.");
    const change = (action: keyof typeof Action) => traced(callSite(), async () => {
      const [rows = []] = readTables(await ask("service", Operation.service, Buffer.concat([Buffer.from([Action[action]]), bytes])));
      const [row] = rows;
      if (!row) throw new AlrError("The Target did not send the state of the service.");
      return serviceOf(row);
    });
    return { name, start: () => change("start"), stop: () => change("stop"), restart: () => change("restart") };
  }

  return {
    info: () => traced(callSite(), async () => infoOf(readTables(await ask("info", Operation.info)))),
    ps: () => traced(callSite(), async () => (readTables(await ask("ps", Operation.processes))[0] ?? []).map(processOf)),
    kill: (id: number) => traced(callSite(), async () => {
      if (!Number.isInteger(id) || id < 1 || id > MAX_PROCESS_ID) throw new TypeError("The number of a process is not correct.");
      await ask("kill", Operation.stopProcess, number32(id));
    }),
    services: () => traced(callSite(), async () => (readTables(await ask("services", Operation.services))[0] ?? []).map(serviceOf)),
    service,
  };
}
