// Files on the Target. The formats are in src/target/op_read.c, op_write.c, op_edit.c, and src/common/found.h.
import { number32, request, runAlr, Status, type Chunk, type Request } from "./broker";
import { chunksOf } from "./command";
import { AlrError, callSite, checkOptions, traced } from "./errors";
import { literalsOf, toExpression } from "./literals";
import { logged } from "./log";
import type { AlrCopyResult, AlrEntry, AlrFiles, AlrGrepOptions, AlrMatch } from "./alr";

export const Operation = { read: 16, write: 17, edit: 18, list: 32, find: 33, search: 34, move: 35, delete: 36, put: 50, get: 51, asRoot: 19 } as const;
const kinds = ["special", "file", "folder", "link", "special"] as const;
/** The first bytes of a file. A null byte there means that it is not a text, as in src/target/op_search.c. */
const TEXT_CHECK_BYTES = 16384;
const PARALLEL = 8;
/** Grep of Claude Code does not search in these folders. */
const versionFolders = new Set([".git", ".svn", ".hg", ".bzr", ".jj", ".sl"]);

const number16 = (value: number) => Buffer.from([value >> 8, value & 0xff]);
type Root = { root?: boolean };
/** The option root puts the operation into another one. See src/common/operations.h. */
const callOf = (operation: number, args: Uint8Array, root = false) =>
  root ? { operation: Operation.asRoot, arguments: Buffer.concat([number16(operation), args]) } : { operation, arguments: args };
const sized = (text: string) => {
  const bytes = Buffer.from(text);
  if (bytes.length > 0xffff) throw new AlrError("A path or a pattern is too long.");
  return Buffer.concat([number16(bytes.length), bytes]);
};
const isWindowsPath = (path: string) => /^([A-Za-z]:|\\\\)/.test(path);
const slashes = (path: string) => (isWindowsPath(path) ? path.replaceAll("\\", "/") : path);
const joined = (folder: string, name: string) => (name === "" ? slashes(folder) : slashes(folder).replace(/\/+$/, "") + "/" + name);
const checkPath = (path: unknown) => {
  if (typeof path !== "string" || path === "") throw new TypeError("The path must be a text.");
  if (path.includes("\0")) throw new TypeError("A path cannot contain a null character.");
  return path;
};

/** The versions of the files that this Script read or wrote: Target and path to version. src/target/version.h
 * explains them. An edit sends the version, so that it fails if another program changed the file. */
const versions = new Map<string, string>();
/** Changes of one file run one after the other, so that each one knows the version of the last one. */
const changes = new Map<string, Promise<unknown>>();
const keyOf = (target: string, path: string) =>
  target + "\0" + (isWindowsPath(path) ? slashes(path).toLowerCase() : path);

function remember(key: string, version: string) {
  if (version) versions.set(key, version);
  else versions.delete(key);
}

async function inOrder<T>(key: string, work: () => Promise<T>): Promise<T> {
  const last = changes.get(key);
  const own = (async () => {
    await last?.catch(() => {}); // Its caller gets the error.
    return work();
  })();
  changes.set(key, own);
  try {
    return await own;
  } finally {
    if (changes.get(key) === own) changes.delete(key);
  }
}

/** Runs <work> for each item, some at the same time. The results keep the order. */
async function parallel<T, R>(items: readonly T[], work: (item: T) => Promise<R>): Promise<R[]> {
  const results: R[] = [];
  let next = 0;
  await Promise.all(Array.from({ length: Math.min(PARALLEL, items.length) }, async () => {
    for (let i = next++; i < items.length; i = next++) {
      const item = items[i];
      if (item !== undefined) results[i] = await work(item);
    }
  }));
  return results;
}

/** Collects records: the size of the rest (2 bytes), then the rest. A record can continue in the next packet. */
function recordReader(onRecord: (record: Buffer) => void) {
  let waiting = Buffer.alloc(0);
  return (_: number, data: Uint8Array) => {
    waiting = Buffer.concat([waiting, data]);
    let at = 0;
    while (waiting.length - at >= 2 && waiting.length - at - 2 >= waiting.readUInt16BE(at)) {
      const size = waiting.readUInt16BE(at);
      onRecord(waiting.subarray(at + 2, at + 2 + size));
      at += 2 + size;
    }
    waiting = waiting.subarray(at);
  };
}

const note = (text: string) => {
  if (text) console.error("note: " + text);
};

/** Bun.Glob does not find a name that starts with a point, but the pattern can ask for it. */
function hiddenFilter(pattern: string) {
  const asked = pattern.split("/").filter((part) => part.startsWith(".")).map((part) => new Bun.Glob(part));
  return (path: string) =>
    path.split("/").every((name) => !name.startsWith(".") || asked.some((glob) => glob.match(name)));
}

/** The folders at the start of a pattern have no special characters, so the search can start there. */
function splitPattern(pattern: string) {
  const parts = pattern.split("/");
  const first = parts.findIndex((part, i) => i === parts.length - 1 || /[*?[\]{}!\\]/.test(part));
  return { folder: parts.slice(0, first).join("/"), rest: parts.slice(first).join("/") };
}

/** The operations in the account of the person, or as root. */
function accessTo(target: string, root: boolean) {
  const ask = (operation: number, args: Uint8Array, onData?: Request["onData"], input?: Request["input"]) =>
    request({ target, ...callOf(operation, args, root), ...(onData ? { onData } : {}), ...(input ? { input } : {}) });

  async function readBytes(path: string, first = 1, last = 0) {
    const parts: Uint8Array[] = [];
    const args = Buffer.concat([number32(first), number32(last), Buffer.from(checkPath(path))]);
    const result = await ask(Operation.read, args, (_, data) => void parts.push(data));
    return { bytes: Buffer.concat(parts), version: result.text };
  }

  async function listFolder(folder: string) {
    const entries: AlrEntry[] = [];
    const result = await ask(Operation.list, Buffer.from(checkPath(folder)), recordReader((record) => {
      const kind = kinds[record.readUInt8(0)] ?? "special";
      entries.push({
        name: record.subarray(17).toString("utf8"), kind, size: kind === "file" ? Number(record.readBigUInt64BE(1)) : null,
        modified: new Date(Number(record.readBigInt64BE(9)) * 1000),
      });
    }));
    return { entries: entries.sort((a, b) => (a.name < b.name ? -1 : 1)), note: result.text };
  }

  async function findIn(folder: string, pattern: string) {
    const found: { path: string; kind: AlrEntry["kind"] }[] = [];
    const result = await ask(Operation.find, Buffer.concat([sized(pattern), Buffer.from(checkPath(folder))]),
      recordReader((record) => {
        found.push({ path: record.subarray(1).toString("utf8"), kind: kinds[record.readUInt8(0)] ?? "special" });
      }));
    return { found, note: result.text };
  }

  async function globIn(folder: string, pattern: string) {
    if (!pattern.includes("/") && !pattern.includes("**")) {
      const { entries, note } = await listFolder(folder);
      return { found: entries.map(({ name, kind }) => ({ path: name, kind })), note };
    }
    // The Target only makes the list shorter. These characters have other rules there.
    const simple = !/[[\]!\\]/.test(pattern) && Buffer.byteLength(pattern) < 256;
    try {
      return await findIn(folder, simple ? pattern : "**/*");
    } catch (error) {
      if (!simple || !(error instanceof AlrError) || error.status !== Status.badRequest) throw error;
      return await findIn(folder, "**/*");
    }
  }

  /** The files that grep must read in full. <path> can also be one file. */
  async function filesIn(path: string, pattern: string) {
    try {
      const { found, note: text } = await findIn(path, pattern || "**/*");
      note(text);
      return found.filter(({ kind }) => kind === "file").map((file) => file.path);
    } catch (error) {
      if (!(error instanceof AlrError)) throw error;
      await readBytes(path, 1, 1).catch(() => {
        throw error;
      });
      return [""];
    }
  }

  async function searchText(path: string, text: string, pattern: string, ignoreCase: boolean) {
    const lines: (AlrMatch & { cut: boolean })[] = [];
    const wanted = Buffer.from(text);
    const args = Buffer.concat([Buffer.from([ignoreCase ? 1 : 0]), number16(wanted.length), wanted, sized(pattern),
      Buffer.from(checkPath(path))]);
    const result = await ask(Operation.search, args, recordReader((record) => {
      const size = record.readUInt16BE(5);
      lines.push({
        cut: record.readUInt8(0) !== 0, line: record.readUInt32BE(1), path: record.subarray(7, 7 + size).toString("utf8"),
        text: record.subarray(7 + size).toString("utf8"),
      });
    }));
    note(result.text);
    return lines;
  }

  async function possibleLines(path: string, expression: RegExp, pattern: string, wanted: (path: string) => boolean) {
    const literals = literalsOf(expression);
    if (literals) {
      const lists = await Promise.all(literals.map((text) => searchText(path, text, pattern, expression.ignoreCase)));
      const lines = new Map(lists.flat().filter((one) => wanted(one.path)).map((one) => [one.path + "\0" + one.line, one]));
      return parallel([...lines.values()], async (one) => {
        if (!one.cut) return one;
        const { bytes } = await readBytes(joined(path, one.path), one.line, one.line);
        return { ...one, text: bytes.toString("utf8").replace(/\r?\n$/, "") };
      });
    }
    let failed = 0;
    const lists = await parallel((await filesIn(path, pattern)).filter(wanted), async (name) => {
      try {
        const { bytes } = await readBytes(joined(path, name));
        if (bytes.subarray(0, TEXT_CHECK_BYTES).includes(0)) return [];
        const lines = bytes.toString("utf8").split(/\r?\n/);
        if (lines.at(-1) === "") lines.pop();
        // Only the matches stay in the memory.
        return lines.map((text, i) => ({ path: name, line: i + 1, text })).filter(({ text }) => expression.test(text));
      } catch (error) {
        if (!(error instanceof AlrError)) throw error;
        failed++;
        return [];
      }
    });
    if (failed > 0) note(failed + " files were not read.");
    return lists.flat();
  }

  async function grep(pattern: string | RegExp, options: AlrGrepOptions) {
    checkOptions("grep", options, ["path", "glob", "ignoreCase", "-i", "root"]);
    if (!options.path) throw new TypeError("grep needs the folder or the file on the Target: grep(pattern, { path }).");
    const path = options.path;
    const expression = toExpression(pattern, options.ignoreCase ?? options["-i"] ?? false);
    const filter = options.glob ?? "";
    const without = filter.startsWith("!") ? new Bun.Glob(filter.slice(1)) : undefined;
    const wanted = (file: string) => {
      const names = file.split("/");
      if (names.slice(0, -1).some((name) => versionFolders.has(name))) return false;
      return !without?.match(filter.includes("/") ? file : names.at(-1) ?? "");
    };
    const lines = await possibleLines(path, expression, without ? "" : filter, wanted);
    return lines.filter(({ text }) => expression.test(text))
      .map(({ path: name, line, text }) => ({ path: joined(path, name), line, text }))
      .sort((a, b) => (a.path === b.path ? a.line - b.line : a.path < b.path ? -1 : 1));
  }

  return { ask, readBytes, listFolder, globIn, grep };
}

export function makeFiles(target: string): AlrFiles {
  const person = accessTo(target, false);
  const root = accessTo(target, true);
  const accessOf = (options: Root) => (options.root ? root : person);

  async function copyWithAlr(args: string[], options: Root): Promise<AlrCopyResult> {
    const { error, stderr, numberOf } = await runAlr(options.root ? [...args, "--root"] : args);
    if (stderr) process.stderr.write(stderr);
    if (error) throw new AlrError(error);
    return { files: numberOf("files"), folders: numberOf("folders"), bytes: numberOf("bytes"), skipped: numberOf("skipped") };
  }

  return {
    read(path, options = {}) {
      return traced(callSite(), async () => {
        checkOptions("read", options, ["offset", "limit", "root"]);
        const { offset = 1, limit } = options;
        if (!Number.isInteger(offset) || offset < 1) throw new TypeError("offset is the number of the first line. It starts at 1.");
        if (limit !== undefined && (!Number.isInteger(limit) || limit < 1)) throw new TypeError("limit is a number of lines.");
        const last = limit === undefined ? 0 : offset + limit - 1;
        const { bytes, version } = await logged(target, "read", () => accessOf(options).readBytes(path, offset, last));
        remember(keyOf(target, path), version);
        return bytes.toString("utf8");
      });
    },
    write(path, data, options = {}) {
      return traced(callSite(), () => inOrder(keyOf(target, checkPath(path)), async () => {
        checkOptions("write", options, ["root"]);
        let bytes = 0;
        async function* counted(): AsyncGenerator<Chunk> {
          for await (const chunk of chunksOf(data)) {
            bytes += chunk.data.length;
            yield chunk;
          }
        }
        const { text } = await logged(target, "write", () =>
          accessOf(options).ask(Operation.write, Buffer.from(path), undefined, counted()));
        remember(keyOf(target, path), text);
        return bytes;
      }));
    },
    edit(path, oldText, newText, options = {}) {
      return traced(callSite(), () => inOrder(keyOf(target, checkPath(path)), async () => {
        checkOptions("edit", options, ["replaceAll", "version", "root"]);
        if (typeof oldText !== "string" || typeof newText !== "string") {
          throw new TypeError("edit needs the old text and the new text: edit(path, oldText, newText).");
        }
        const version = options.version ?? versions.get(keyOf(target, path));
        if (!version) {
          throw new AlrError("This Script did not read " + path + ". Call read() before edit(), so that no change of another "
            + "program is lost. Or give the version of \"alr read\": edit(path, oldText, newText, { version }).");
        }
        const args = Buffer.concat([Buffer.from([options.replaceAll ? 1 : 0, version.length]), Buffer.from(version), Buffer.from(path)]);
        const input: Chunk[] = [{ channel: 1, data: Buffer.from(oldText) }, { channel: 2, data: Buffer.from(newText) }];
        const { code, text } = await logged(target, "edit", () => accessOf(options).ask(Operation.edit, args, undefined, input));
        remember(keyOf(target, path), text);
        return code;
      }));
    },
    glob(pattern, options = {}) {
      return traced(callSite(), async () => {
        checkOptions("glob", options, ["cwd", "dot", "absolute", "onlyFiles", "root"]);
        const { cwd, dot = false, absolute = false, onlyFiles = true } = options;
        const isFull = pattern.startsWith("/") || isWindowsPath(pattern);
        if (cwd === undefined && !isFull) throw new TypeError("glob needs a folder on the Target: glob(pattern, { cwd }).");
        const relative = slashes(pattern).replace(/^(\.\/+)+/, "");
        if (relative.split("/").includes("..")) throw new TypeError("The pattern of glob cannot contain \"..\".");
        const { folder, rest } = splitPattern(relative);
        const base = isFull ? folder + (/^([A-Za-z]:)?$/.test(folder) ? "/" : "") : joined(cwd ?? "", folder);
        const matcher = new Bun.Glob(rest);
        const visible = dot ? () => true : hiddenFilter(rest);
        const { found, note: text } = await logged(target, "find", () => accessOf(options).globIn(base, rest));
        note(text);
        return found.filter(({ path, kind }) => (kind === "file" || !onlyFiles) && matcher.match(path) && visible(path))
          .map(({ path }) => (absolute || isFull ? joined(base, path) : folder ? folder + "/" + path : path)).sort();
      });
    },
    grep(pattern, options) {
      return traced(callSite(), () => logged(target, "search", () => accessOf(options ?? {}).grep(pattern, options ?? {})));
    },
    list(folder, options = {}) {
      return traced(callSite(), async () => {
        checkOptions("list", options, ["root"]);
        const { entries, note: text } = await logged(target, "list", () => accessOf(options).listFolder(folder));
        note(text);
        return entries;
      });
    },
    move(from, to, options = {}) {
      return traced(callSite(), async () => {
        checkOptions("move", options, ["replace", "root"]);
        const args = Buffer.concat([Buffer.from([options.replace ? 1 : 0]), sized(checkPath(from)), Buffer.from(checkPath(to))]);
        await logged(target, "move", () => accessOf(options).ask(Operation.move, args));
        versions.delete(keyOf(target, from));
        versions.delete(keyOf(target, to));
      });
    },
    rm(path, options = {}) {
      return traced(callSite(), async () => {
        checkOptions("rm", options, ["recursive", "root"]);
        const args = Buffer.concat([Buffer.from([options.recursive ? 1 : 0]), Buffer.from(checkPath(path))]);
        const { code } = await logged(target, "delete", () => accessOf(options).ask(Operation.delete, args));
        versions.delete(keyOf(target, path));
        return code;
      });
    },
    push(localPath, path, options = {}) {
      return traced(callSite(), () => {
        checkOptions("push", options, ["executable", "root"]);
        const patterns = (options.executable ?? []).flatMap((pattern) => ["--executable", pattern]);
        return copyWithAlr(["push", target, checkPath(localPath), checkPath(path), ...patterns], options);
      });
    },
    pull(path, localPath, options = {}) {
      return traced(callSite(), () => {
        checkOptions("pull", options, ["root"]);
        return copyWithAlr(["pull", target, checkPath(path), checkPath(localPath)], options);
      });
    },
    copyTo(path, other, otherPath, options = {}) {
      return traced(callSite(), () => {
        checkOptions("copyTo", options, ["root", "otherRoot"]);
        return copyBetween({ target, path: checkPath(path), root: options.root ?? false },
          { target: other.name, path: checkPath(otherPath), root: options.otherRoot ?? false });
      });
    },
  };
}

type Place = { target: string; path: string; root: boolean };

/** Counts the entries of a copy. The format is in src/common/copy.h. */
function copyCounter() {
  const kind = { folder: 1, fileEnd: 4, link: 5, special: 6 };
  const result: AlrCopyResult = { files: 0, folders: 0, bytes: 0, skipped: 0 };
  let waiting = Buffer.alloc(0);
  const add = (data: Uint8Array) => {
    waiting = Buffer.concat([waiting, data]);
    while (waiting.length >= 3 && waiting.length >= 3 + waiting.readUInt16BE(1)) {
      const size = waiting.readUInt16BE(1);
      const value = waiting.subarray(3, 3 + size);
      if (waiting[0] === kind.folder) result.folders++;
      if (waiting[0] === kind.fileEnd) {
        result.files++;
        result.bytes += Number(value.readBigUInt64BE());
      }
      if (waiting[0] === kind.link || waiting[0] === kind.special) {
        result.skipped++;
        note("not copied, because it is " + (waiting[0] === kind.link ? "a link: " : "a special file: ") + value.toString("utf8"));
      }
      waiting = waiting.subarray(3 + size);
    }
  };
  return { result, add };
}

/** The data goes from one Target through this PC to the other Target. Nothing is saved here. */
async function copyBetween(from: Place, to: Place): Promise<AlrCopyResult> {
  const counter = copyCounter();
  const { readable, writable } = new TransformStream<Chunk, Chunk>();
  const writer = writable.getWriter();
  const stop = new AbortController();
  const read = logged(from.target, "pull", () => request({
    ...callOf(Operation.get, Buffer.from(from.path), from.root), target: from.target, signal: stop.signal,
    onData: async (channel, data) => {
      if (channel === 0) counter.add(data);
      await writer.write({ channel, data });
    },
  })).then(() => writer.close(), async (error: unknown) => {
    // The other Target then gets no END, so it deletes the file that is not complete.
    await writer.abort(error).catch(() => {});
    throw error;
  });
  const write = logged(to.target, "push", () => request({
    ...callOf(Operation.put, Buffer.from(to.path), to.root), target: to.target, input: readable, signal: stop.signal,
  })).catch(async (error: unknown) => {
    stop.abort();
    await readable.cancel(error).catch(() => {});
    throw error;
  });
  const [readEnd, writeEnd] = await Promise.allSettled([read, write]);
  // A problem on one side also stops the other side. That one has only the status "canceled", or no text at all.
  if (readEnd.status === "fulfilled" && writeEnd.status === "fulfilled") return counter.result;
  const failed: unknown[] = [readEnd, writeEnd].flatMap((end) => (end.status === "rejected" ? [end.reason] : []));
  throw failed.find((error) => error instanceof AlrError && error.status !== Status.canceled)
    ?? failed.find((error) => error instanceof Error) ?? new AlrError("The copy failed.");
}
