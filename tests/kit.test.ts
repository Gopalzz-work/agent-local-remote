import { afterEach, beforeEach, expect, test } from "bun:test";
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { program } from "./rig";

// "alr kit" copies the folder "kit" beside the program. Each test makes its own one, so that the result
// does not depend on the systems that the build made programs for.
const FILES = ["setup.ps1", "setup.sh", "windows-x64/alr-target.exe", "linux-x64/alr-target", "linux-arm64/alr-target"];

let root: string;
beforeEach(() => {
  root = mkdtempSync(join(tmpdir(), "alr \u03a9-kit-"));
  mkdirSync(join(root, "bin"));
  cpSync(program("alr"), join(root, "bin", basename(program("alr"))));
});
afterEach(() => rmSync(root, { recursive: true }));

function source(files: string[]) {
  for (const file of files) {
    mkdirSync(dirname(join(root, "bin/kit", file)), { recursive: true });
    writeFileSync(join(root, "bin/kit", file), `content of ${file}`);
  }
}

const kit = (...args: string[]) => alr([], ...args);

async function alr(options: string[], ...args: string[]) {
  const child = Bun.spawn([join(root, "bin", basename(program("alr"))), ...options, "kit", ...args],
    { cwd: root, env: { ...process.env, ALR_STATE_DIR: join(root, "state") }, stdin: "ignore", stdout: "pipe", stderr: "pipe" });
  const [out, err, code] = await Promise.all([
    new Response(child.stdout).text(), new Response(child.stderr).text(), child.exited]);
  return { code, out, err };
}

test("the Setup Kit has the files for each system", async () => {
  source(FILES);
  const folder = join(root, "usb drive", "kit \u03a9");
  const result = await kit(folder);
  expect(result).toMatchObject({ code: 0, err: "" });
  expect(result.out).toContain("setup.ps1");
  expect(result.out).toContain("setup.sh");
  for (const file of FILES) expect(readFileSync(join(folder, file), "utf8")).toBe(`content of ${file}`);
  if (process.platform !== "win32") {
    expect(statSync(join(folder, "linux-arm64/alr-target")).mode & 0o777).toBe(0o755);
  }
});

test("a second Setup Kit in the same folder replaces the files, also with a relative path", async () => {
  source(FILES);
  expect((await kit("kit")).code).toBe(0);
  writeFileSync(join(root, "bin/kit/setup.ps1"), "new");
  writeFileSync(join(root, "kit/other.txt"), "keep");
  expect((await kit("kit")).code).toBe(0);
  expect(readFileSync(join(root, "kit/setup.ps1"), "utf8")).toBe("new");
  expect(readFileSync(join(root, "kit/other.txt"), "utf8")).toBe("keep");
});

test("a missing program for one system gives a note", async () => {
  source(["setup.ps1", "setup.sh", "windows-x64/alr-target.exe"]);
  const result = await kit("kit");
  expect(result.code).toBe(0);
  expect(result.err).toBe(
    "note: The Setup Kit has no linux-x64/alr-target.\nnote: The Setup Kit has no linux-arm64/alr-target.\n");
  expect(existsSync(join(root, "kit/linux-x64"))).toBe(false);
});

test("JSON output has the folder and the notes", async () => {
  source(["setup.ps1", "windows-x64/alr-target.exe"]);
  const result = JSON.parse((await alr(["--json"], "kit")).out);
  expect(result).toMatchObject({ exitCode: 0, error: null, data: { folder: "kit", files: 2 } });
  expect(result.stdout).toStartWith("The Setup Kit is in kit\n");
  expect(result.stderr).toStartWith("note: The Setup Kit has no setup.sh.\n");
  const failed = JSON.parse((await alr(["--json"], "bin/kit/setup.ps1/kit")).out);
  expect(failed).toMatchObject({ exitCode: 255, error: "The file setup.ps1 cannot be copied to the Setup Kit." });
});

test("without its files, alr kit fails and makes no folder", async () => {
  expect(await kit("kit")).toEqual({
    code: 255, out: "", err: "error: The files of the Setup Kit are missing beside the program alr. Install alr again.\n" });
  expect(existsSync(join(root, "kit"))).toBe(false);
});

test("a folder that cannot be made is an error, and no folder is a usage error", async () => {
  source(FILES);
  writeFileSync(join(root, "file"), "");
  expect(await kit("file/kit")).toMatchObject({ code: 255, out: "" });
  expect(await kit()).toEqual({ code: 255, out: "", err: "usage: alr kit <folder>\n" });
});

test("the build makes the source of the Setup Kit for this system", () => {
  const folder = join(dirname(program("alr")), "kit");
  const system = process.platform === "win32" ? "windows-x64/alr-target.exe"
    : process.arch === "arm64" ? "linux-arm64/alr-target" : "linux-x64/alr-target";
  expect(readFileSync(join(folder, system)).equals(readFileSync(program("alr-target")))).toBe(true);
  expect(existsSync(join(folder, "setup.ps1"))).toBe(true);
});
