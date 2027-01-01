// The names that a Script of "alr script" can use. All of them work on a Target, and all paths there are full
// paths. For files and programs on this PC, use Bun: Bun.file(path), Bun.write(path, data), Bun.$`command`.
//
//   alr script 192.168.1.20 <<'EOF'
//   const text = await read("/etc/hosts");
//   for (const file of await glob("**/*.conf", { cwd: "/etc" })) console.log(file);
//   const other = target("192.168.1.21");
//   await other.write("/tmp/hosts", text);
//   console.log(await other.$`wc -l /tmp/hosts`.text());
//   EOF
//
// A failed function throws an error. The Script then ends with exit code 1 and the number of its line.

/** A text, bytes, or a file of this PC: Bun.file(path). */
export type AlrData = string | ArrayBuffer | ArrayBufferView | Blob;
export type AlrSimpleValue = string | number | bigint | boolean;
/** An array gives one argument for each item. { raw } goes into the command with no quotes. */
export type AlrValue = AlrSimpleValue | readonly AlrSimpleValue[] | { readonly raw: string };

export interface AlrShellOutput {
  readonly exitCode: number;
  readonly stdout: Buffer;
  readonly stderr: Buffer;
  text(): string;
  json(): unknown;
  bytes(): Uint8Array;
  arrayBuffer(): ArrayBuffer;
  blob(): Blob;
}

/**
 * A command that starts at "await". An exit code other than 0 throws a ShellError with exitCode, stdout and stderr.
 * The output is also printed, but not after quiet() and the functions that read it, such as text().
 */
export interface AlrCommand extends Promise<AlrShellOutput> {
  /** The working folder. The default is the home folder. */
  cwd(folder: string): this;
  /**
   * More environment variables. Use them for a password: other accounts of the Target cannot read them, but they can
   * possibly read the command and its arguments.
   */
  env(variables: Record<string, string | undefined>): this;
  /** Another shell, for example "cmd", "pwsh" or "sh". The default is PowerShell on Windows and bash on Linux. */
  shell(shell: string): this;
  /** Run as root. Only on Linux. */
  root(): this;
  /** The standard input. Without it, the input is empty. */
  stdin(data: AlrData): this;
  /**
   * A command that runs longer is not stopped. It becomes a Job, and "await" throws a LongCommandError. The default
   * is 120 seconds. For work that is always long, use job(). If it cannot become a Job now, because 32 Jobs run or
   * its input continues, a note on stderr says it, and the command continues until the Script ends.
   */
  limit(seconds: number): this;
  /** Do not print the output. */
  quiet(): this;
  /** Do not throw an error for an exit code other than 0. */
  nothrow(): this;
  throws(value: boolean): this;
  text(): Promise<string>;
  json(): Promise<unknown>;
  /** The lines of stdout. Use await, or for await. */
  lines(): Promise<string[]> & AsyncIterable<string>;
  bytes(): Promise<Uint8Array>;
  arrayBuffer(): Promise<ArrayBuffer>;
  blob(): Promise<Blob>;
  /** Starts the command as a Job. It continues after the end of the Script. */
  job(): Promise<AlrJob>;
}

/**
 * The command still runs, as a Job. Do not start it again. To continue:
 *   try { await $`make`; } catch (error) {
 *     if (!error.job) throw error;
 *     const rest = await error.job.read({ from: error.position, follow: true });
 *   }
 */
export interface AlrLongCommandError extends Error {
  readonly job: AlrJob;
  /** The place in the output of the Job after stdout and stderr of this error. */
  readonly position: number;
  readonly stdout: Buffer;
  readonly stderr: Buffer;
}

export interface AlrShell {
  /**
   * Runs a command in the shell of the Target. Each ${value} is one argument, with correct quotes for the shell.
   * A value also works in "..." and in '...'. If the place of a value is not clear, the command does not run. A
   * backslash stays as it is, so $`dir C:\new` is correct.
   */
  (strings: TemplateStringsArray, ...values: AlrValue[]): AlrCommand;
  /** Default values for the next commands on this Target. */
  cwd(folder?: string): AlrShell;
  env(variables?: Record<string, string | undefined>): AlrShell;
  nothrow(): AlrShell;
  throws(value: boolean): AlrShell;
}

export interface AlrJobInfo {
  readonly number: number;
  /** "lost": it did not end normally, for example because the Target restarted. */
  readonly state: "runs" | "ended" | "stopped" | "lost" | "unknown";
  /** null while it runs, and if it is lost. */
  readonly exitCode: number | null;
  readonly seconds: number;
  /** The start of the command. */
  readonly command: string;
  /** The name of the PC that started it, or null if the Target does not know it. */
  readonly controller: string | null;
  /** This PC started it. */
  readonly own: boolean;
}

export interface AlrJob {
  readonly number: number;
  /**
   * The output from <from>: 0, or <position> of an earlier read. With <follow> it waits for the end of the Job.
   */
  read(options?: { from?: number; follow?: boolean }): Promise<AlrJobInfo & { stdout: string; stderr: string; position: number }>;
  /** Waits for the end. It does not throw for an exit code other than 0. <limit> is in seconds, and then it throws. */
  wait(options?: { limit?: number }): Promise<AlrJobInfo>;
  /** Sends input. Add "\n" for a line. With <end> the Job then reads the end of its input. */
  send(data: AlrData, options?: { end?: boolean }): Promise<void>;
  stop(): Promise<AlrJobInfo>;
}

export interface AlrEntry {
  name: string;
  kind: "file" | "folder" | "link" | "special";
  /** Bytes. null if it is not a file. */
  size: number | null;
  modified: Date;
}

export interface AlrMatch {
  /** The full path, for read() and edit(). */
  path: string;
  line: number;
  text: string;
}

/**
 * Commands and the operations on files use the account of the person who did the setup of the Target.
 */
export interface AlrRootOption {
  /** Use root. Only on Linux. */
  root?: boolean;
}

export interface AlrGrepOptions extends AlrRootOption {
  /** A folder with all folders in it, or one file. */
  path?: string;
  /** Only these files, for example "*.ts" or "*.{c,h}" in each folder. "!*.min.js" leaves files out. */
  glob?: string;
  ignoreCase?: boolean;
  "-i"?: boolean;
}

export interface AlrCopyResult {
  files: number;
  folders: number;
  bytes: number;
  /** Links and special files are not copied. */
  skipped: number;
}

export interface AlrFiles {
  /** Reads a text file. <offset> is the first line, from 1, and <limit> is the number of lines. */
  read(path: string, options?: { offset?: number; limit?: number } & AlrRootOption): Promise<string>;
  /** Replaces the full file or makes a new one, with its folders. Returns the number of bytes. */
  write(path: string, data: AlrData, options?: AlrRootOption): Promise<number>;
  /**
   * Replaces an exact text. The Script must read or write the file before, and the edit fails if another program
   * changed it after that. It also fails if the old text is missing, or if it occurs more than one time without
   * <replaceAll>. <version> is the version from "alr read". Returns the number of replacements.
   */
  edit(
    path: string, oldText: string, newText: string, options?: { replaceAll?: boolean; version?: string } & AlrRootOption,
  ): Promise<number>;
  // Finds files with the rules of Bun.Glob: "*.c" is only in the folder <cwd>, and "**/*.c" is in all folders. The
  // paths start at <cwd>, are sorted and have "/" on each system. A pattern can also start with a full path.
  glob(
    pattern: string, options?: { cwd?: string; dot?: boolean; absolute?: boolean; onlyFiles?: boolean } & AlrRootOption,
  ): Promise<string[]>;
  /**
   * Finds lines with a regular expression, as Grep of Claude Code. It searches hidden files and node_modules too,
   * but not .git. An expression with no fixed text, such as /\d+/, must transfer each file, so use <glob> then.
   */
  grep(pattern: string | RegExp, options: AlrGrepOptions): Promise<AlrMatch[]>;
  list(folder: string, options?: AlrRootOption): Promise<AlrEntry[]>;
  /** <to> is the full new path. Only with <replace> it replaces a file. */
  move(from: string, to: string, options?: { replace?: boolean } & AlrRootOption): Promise<void>;
  /** Deletes a file, or with <recursive> a folder with everything in it. Returns the number of deleted entries. */
  rm(path: string, options?: { recursive?: boolean } & AlrRootOption): Promise<number>;
  /**
   * Copies a file or a folder from this PC to the Target. The last path is the full new path, not the folder above
   * it. Files with a name in <executable>, for example ["*.sh"], can run on Linux.
   */
  push(localPath: string, path: string, options?: { executable?: string[] } & AlrRootOption): Promise<AlrCopyResult>;
  /** Copies a file or a folder from the Target to this PC. */
  pull(path: string, localPath: string, options?: AlrRootOption): Promise<AlrCopyResult>;
  /**
   * Copies a file or a folder to another Target, or to another place on the same Target. <root> is for this Target, and
   * <otherRoot> is for the other one.
   */
  copyTo(
    path: string, other: { readonly name: string }, otherPath: string, options?: { otherRoot?: boolean } & AlrRootOption,
  ): Promise<AlrCopyResult>;
}

/** null is a value that the Target does not know, for example because a right is missing. */
export interface AlrSystemInfo {
  readonly host: string | null;
  readonly system: "windows" | "linux" | "other";
  /** For example "Windows 11 Pro 25H2 (10.0.26200.1)" or "Ubuntu 26.04 LTS, kernel 7.0.0". */
  readonly version: string | null;
  readonly architecture: "x64" | "arm64" | "other";
  readonly processor: string | null;
  readonly processors: number | null;
  readonly memoryBytes: number | null;
  readonly memoryFreeBytes: number | null;
  readonly uptimeSeconds: number | null;
  /** The disks of the Target, without network disks. */
  readonly disks: readonly { path: string; type: string | null; sizeBytes: number | null; freeBytes: number | null }[];
  /** For example { network: "eth0", address: "192.168.1.20/24" }. */
  readonly addresses: readonly { network: string; address: string }[];
}

export interface AlrProcess {
  readonly id: number;
  readonly parent: number;
  readonly user: string | null;
  readonly memoryBytes: number | null;
  readonly cpuSeconds: number | null;
  readonly name: string;
  /** The command line. A long one is cut. */
  readonly command: string | null;
}

export interface AlrService {
  /** On Linux without ".service". */
  readonly name: string;
  /** "finished": it did its work and ended (Linux). "failed" is only on Linux, and "paused" only on Windows. */
  readonly state: "running" | "finished" | "stopped" | "starting" | "stopping" | "paused" | "failed" | "unknown";
  /** "automatic": it starts with the system. "disabled": it cannot start. */
  readonly start: "automatic" | "manual" | "disabled" | null;
  /** The number of its process. */
  readonly process: number | null;
  readonly title: string | null;
}

/** Each function waits for the new state and returns it. A start of a service that runs is not an error. */
export interface AlrServiceControl {
  readonly name: string;
  start(): Promise<AlrService>;
  /** On Windows, it fails if another running service needs this one. */
  stop(): Promise<AlrService>;
  restart(): Promise<AlrService>;
}

export interface AlrSystem {
  /** The system, processor, memory, disks and network addresses of the Target. */
  info(): Promise<AlrSystemInfo>;
  /** All processes: (await ps()).filter((one) => one.name === "node"). */
  ps(): Promise<AlrProcess[]>;
  /** Stops one process with its number, and waits for its end. The processes that it started continue. */
  kill(id: number): Promise<void>;
  services(): Promise<AlrService[]>;
  /** One service: await service("nginx").restart(). */
  service(name: string): AlrServiceControl;
}

export interface AlrTarget extends AlrFiles, AlrSystem {
  readonly name: string;
  $: AlrShell;
  /** Runs a program with no shell. Each argument goes to the program with no change. */
  exec(program: string, args?: readonly string[]): AlrCommand;
  /** A Job that was started before. */
  job(number: number): AlrJob;
  jobs(): Promise<AlrJobInfo[]>;
}

export interface AlrKnownTarget {
  /** null: it has no name. "alr name" gives one. */
  readonly name: string | null;
  /** The newest address with its port. */
  readonly address: string | null;
  /** The start of its key. */
  readonly key: string;
}

declare global {
  /** Selects a Target by its name or address: const other = target("build-pc"); await other.$`hostname`. */
  function target(name: string): AlrTarget;
  /** The Targets that this PC knows. */
  function targets(): Promise<AlrKnownTarget[]>;
  // These work on the Target of "alr script <target>".
  const $: AlrTarget["$"];
  const exec: AlrTarget["exec"];
  const job: AlrTarget["job"];
  const jobs: AlrTarget["jobs"];
  const read: AlrTarget["read"];
  const write: AlrTarget["write"];
  const edit: AlrTarget["edit"];
  const glob: AlrTarget["glob"];
  const grep: AlrTarget["grep"];
  const list: AlrTarget["list"];
  const move: AlrTarget["move"];
  const rm: AlrTarget["rm"];
  const push: AlrTarget["push"];
  const pull: AlrTarget["pull"];
  const copyTo: AlrTarget["copyTo"];
  const info: AlrTarget["info"];
  const ps: AlrTarget["ps"];
  const kill: AlrTarget["kill"];
  const services: AlrTarget["services"];
  const service: AlrTarget["service"];
}
