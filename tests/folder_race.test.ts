// Another program changes a folder while alr deletes it. The files outside must stay.
import { afterEach, beforeEach, expect, test } from "bun:test";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { program } from "./rig";

const windows = process.platform === "win32";
let root: string;
let victim: string;
let outside: string;
beforeEach(() => {
  root = mkdtempSync(join(tmpdir(), "alr-race-"));
  victim = join(root, "victim");
  outside = join(root, "outside");
  for (const folder of [join(victim, "sub"), outside]) {
    mkdirSync(folder, { recursive: true });
    writeFileSync(join(folder, "a.txt"), "a");
    writeFileSync(join(folder, "b.txt"), "b");
  }
});
afterEach(() => rmSync(root, { recursive: true }));

/** Runs the deletion, and calls <change> one time before the step <at>. Returns all steps. */
async function remove(at: string, change: () => void) {
  const child = Bun.spawn([program("folder_check"), victim], { stdin: "pipe", stdout: "pipe", stderr: "inherit" });
  const steps: string[] = [];
  let text = "";
  let changed = false;
  for await (const part of child.stdout) {
    text += new TextDecoder().decode(part);
    const lines = text.split("\n");
    text = lines.pop()!;
    for (const line of lines) {
      steps.push(line);
      if (!/^(entry|leave|error) /.test(line)) continue;
      if (line === at && !changed) {
        changed = true;
        change();
      }
      child.stdin.write("\n");
      child.stdin.flush();
    }
  }
  expect(await child.exited).toBe(0);
  expect(changed).toBe(true);
  return steps;
}

const outsideStays = () => {
  expect(readdirSync(outside).sort()).toEqual(["a.txt", "b.txt"]);
  expect(readFileSync(join(outside, "a.txt"), "utf8")).toBe("a");
};

test("without a change, the folder goes away", async () => {
  await remove("entry victim", () => {});
  expect(existsSync(victim)).toBe(false);
  outsideStays();
});

test("a link that replaces a folder before the visit is deleted, and not followed", async () => {
  await remove("entry victim/sub", () => {
    renameSync(join(victim, "sub"), join(root, "moved"));
    symlinkSync(outside, join(victim, "sub"), "junction");
  });
  outsideStays();
  expect(existsSync(victim)).toBe(false);
});

test("a link that replaces a folder during the visit is not followed", async () => {
  await remove("entry victim/sub/a.txt", () => {
    if (windows) {
      // Windows keeps the folder in its place while alr has it open.
      expect(() => renameSync(join(victim, "sub"), join(root, "moved"))).toThrow();
      return;
    }
    renameSync(join(victim, "sub"), join(root, "moved"));
    symlinkSync(outside, join(victim, "sub"));
  });
  outsideStays();
});

test.if(windows)("a folder that becomes a junction during the visit is not followed", async () => {
  const steps = await remove("entry victim/sub/a.txt", () => {
    const sub = join(victim, "sub");
    for (const name of readdirSync(sub)) rmSync(join(sub, name));
    makeJunction(sub, outside);
    // The path leads outside now.
    expect(readdirSync(sub).sort()).toEqual(["a.txt", "b.txt"]);
  });
  outsideStays();
  expect(steps.at(-1)).toBe("end");
});

/** Changes an empty folder into a junction, with the same folder ID. mklink cannot do this. */
function makeJunction(folder: string, to: string) {
  const { dlopen, ptr } = require("bun:ffi");
  const { symbols } = dlopen("kernel32.dll", {
    CreateFileW: { args: ["ptr", "u32", "u32", "ptr", "u32", "u32", "ptr"], returns: "u64" },
    DeviceIoControl: { args: ["u64", "u32", "ptr", "u32", "ptr", "u32", "ptr", "ptr"], returns: "i32" },
    CloseHandle: { args: ["u64"], returns: "i32" },
  });
  const wide = (text: string) => Buffer.from(`${text}\0`, "utf16le");
  const real = wide(`\\??\\${to}`);
  const shown = wide(to);
  const data = Buffer.alloc(16 + real.length + shown.length);
  data.writeUInt32LE(0xa0000003, 0);
  data.writeUInt16LE(data.length - 8, 4);
  data.writeUInt16LE(real.length - 2, 10);
  data.writeUInt16LE(real.length, 12);
  data.writeUInt16LE(shown.length - 2, 14);
  real.copy(data, 16);
  shown.copy(data, 16 + real.length);
  const path = wide(folder);
  const size = Buffer.alloc(4);
  // GENERIC_WRITE, share all, OPEN_EXISTING, BACKUP_SEMANTICS | OPEN_REPARSE_POINT, FSCTL_SET_REPARSE_POINT.
  const handle = symbols.CreateFileW(ptr(path), 0x40000000, 7, null, 3, 0x02200000, null);
  const done = symbols.DeviceIoControl(handle, 0x900a4, ptr(data), data.length, null, 0, ptr(size), null);
  symbols.CloseHandle(handle);
  if (!done) throw new Error("The folder did not become a junction.");
}
