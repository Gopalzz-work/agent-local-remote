import { afterAll, afterEach, beforeAll, expect, test } from "bun:test";
import { appendFileSync, copyFileSync, cpSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { arch, cpus, hostname } from "node:os";
import { dirname, join } from "node:path";
import { Client, hello, Type } from "./broker_client";
import { program, Rig, run } from "./rig";
import { controller, exe, NEXT, OLD } from "./versions";

const windows = process.platform === "win32";
const bun = process.execPath;

const systemd = !windows && existsSync("/run/systemd/system");

let rig: Rig;
let other: Rig;
let work = "";
let count = 0;
beforeAll(async () => {
  rig = await Rig.start();
  other = await Rig.start();
  // The first Controller can use both Targets.
  appendFileSync(join(rig.controller, "trusted_targets"), readFileSync(join(other.controller, "trusted_targets")));
  appendFileSync(join(other.target, "trusted_controllers"), readFileSync(join(rig.target, "trusted_controllers")));
});
afterAll(async () => {
  await rig.stop();
  await other.stop();
});
afterEach(() => {
  expect(readdirSync(join(rig.controller, "script"))).toEqual([]);
});

/** An empty folder on the "Target". It has a space and a quote in its name. */
function folder() {
  work = join(rig.root, "it's " + ++count);
  mkdirSync(work);
  return work;
}
const put = (name: string, text: string | Uint8Array) => {
  const path = join(work, name);
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, text);
  return path;
};
const slashes = (path: string) => (windows ? path.replaceAll("\\", "/") : path);
const script = (source: string, ...options: string[]) => rig.alrInput(source, ...options, "script", rig.address);
/** The values become constants of the Script. The result is what it gives to done(). */
async function value(source: string, constants: Record<string, unknown> = {}): Promise<any> {
  const names = Object.entries(constants).map(([name, one]) => "const " + name + " = " + JSON.stringify(one) + ";").join("");
  const result = await rig.alrInput(
    names + "const done = (x: unknown) => console.log('\\n@@' + JSON.stringify(x));" + source, "--full", "script", rig.address);
  expect(result.err).toBe("");
  expect(result.code).toBe(0);
  return JSON.parse(result.out.split("\n@@").at(-1)!);
}
const log = () => readdirSync(join(rig.controller, "log")).map((name) => readFileSync(join(rig.controller, "log", name), "utf8")).join("");

/** Prints its arguments as JSON. */
const echo = () => put("echo.js", "await Bun.write(Bun.stdout, JSON.stringify(process.argv.slice(2)))");

const nasty = [
  "a b", "", "it's", 'say "hi"', "$HOME $(whoami) `whoami` %PATH% $env:PATH", "a;b|c&d>e<f", "end\\", "a b\\", 'q\\"q', "*", "~",
  "line 1\nline 2", "-rf", "--", "#x", "@x", "(x)", "{x}", "a,b", "\u00e4\u{1f600}", "\u2018x\u2019 \u201cy\u201d", "'; exit 9; '", '"; exit 9; "', "!x", "x'",
];

// The command $

test("each value of a command arrives with no change", async () => {
  folder();
  // Bun removes a first "--". Windows PowerShell has no correct quotes for the last kind, see the next test.
  const constants = { bun, file: echo(), nasty: nasty.filter((one) => one !== "--" && !(windows && one.startsWith('"'))) };
  const single = await value("const all = []; for (const one of nasty) all.push((await $`${bun} ${file} ${one} x${one}y`.json())); done(all)", constants);
  expect(single).toEqual(constants.nasty.map((one) => [one, "x" + one + "y"]));
  expect(await value("done(await $`${bun} ${file} ${nasty} end`.json())", constants)).toEqual([...constants.nasty, "end"]);
  expect(await value("done(await exec(bun, [file, 'first', ...nasty]).json())", { ...constants, nasty })).toEqual(["first", ...nasty]);
}, 180_000);

test("a command that runs longer than its limit becomes a Job, and the error has the Job", async () => {
  const result = await value(`
    try { await exec(bun, ["-e", "console.log('one'); await Bun.sleep(6000); console.log('two'); process.exit(3)"]).limit(1).quiet(); }
    catch (error) {
      const rest = await error.job.read({ from: error.position, follow: true });
      const info = (await jobs()).find((one) => one.number === error.job.number);
      done([error.name, error.status, error.message, error.stdout.toString() + rest.stdout, rest.exitCode, typeof info.controller, info.own]);
    }`, { bun });
  expect(result).toEqual(["LongCommandError", 13, expect.stringMatching(/^The command still runs after 1 s\. It is now Job \d+\.$/), "one\ntwo\n", 3, "string", true]);
  const wrong = await script("await $`exit 0`.limit(0)");
  expect(wrong.code).toBe(1);
  expect(wrong.err).toContain("The limit is a number of seconds from 1 to 4000000.");
});

test("a Script says it if a command cannot become a Job", async () => {
  const waits = windows ? ["findstr", ["x"]] : ["cat", []];
  const result = await script(`
    const all = [];
    for (let i = 0; i < 4; i++) all.push(...await Promise.all(Array.from({ length: 8 }, () => exec(${JSON.stringify(waits[0])}, ${JSON.stringify(waits[1])}).job())));
    try { console.log(await exec(${JSON.stringify(bun)}, ["-e", "await Bun.sleep(3000); console.log('end')"]).limit(1).text()); }
    finally { await Promise.all(all.map((one) => one.stop())); }`);
  expect(result).toMatchObject({ code: 0, out: "end\n\n" });
  expect(result.err).toBe("note: The command runs longer than its limit, but it cannot become a Job, because too many Jobs run on the Target. " +
    "It stops if alr or the connection stops. It becomes a Job when another Job ends.\n");
}, 120_000);

test("a value in quotes stays in them", async () => {
  folder();
  const constants = { bun, file: echo(), nasty: nasty.filter((one) => !one.includes('"') || !windows) };
  const source = "const all = []; for (const one of nasty) all.push((await $`${bun} ${file} \"<${one}>\" '<${one}>'`.json())); done(all)";
  // Windows PowerShell itself loses a backslash before the last quote of an argument.
  expect(await value(source, constants)).toEqual(constants.nasty.map((one) => ["<" + one + ">", "<" + one + ">"]));
}, 180_000);

test("a value as a part of a path is one argument", async () => {
  folder();
  put("sub dir/file 1.txt", "found");
  const print = windows ? "Get-Content" : "cat";
  const source = "done([await $`" + print + " ${work}/sub\\\\ dir/x`.nothrow().text(), await $`" + print + " ${work}/${sub}/file${space}1.txt`.text()])";
  const [, text] = await value(source, { work, sub: "sub dir", space: " " });
  expect(text.trim()).toBe("found");
});

test("a command does not run if the place of a value is not clear", async () => {
  const cases = windows
    ? ["$`echo @'\n${v}\n'@`", "$`echo 1 # ${v}`", "$`echo $${v}`", "$`echo 'a'${v}`", "$`echo \\`${v}`", "$`echo ${undefined}`"]
    : ["$`cat <<EOF\n${v}\nEOF`", "$`echo 1 # ${v}`", "$`echo $${v}`", "$`echo \\`echo ${v}\\``", "$`echo ${null}`"];
  for (const one of cases) {
    const { code, out, err } = await script("const v = 'x'; await " + one);
    expect([one, code, out]).toEqual([one, 1, ""]);
    expect(err).toMatch(/^error: TypeError: A value /);
  }
}, 60_000);

test.if(!windows)("bash: values in nested commands and after quotes", async () => {
  const v = "a ' \" $(exit 3) `x` \\";
  const result = await value(
    "done([await $`echo \"$(printf %s ${v})\"`.text(), await $`printf '%s' \"${v}\"'${v}'${v}`.text(), await $`printf %s \"\\${HOME:+set}\"${v}`.text()])", { v });
  expect(result).toEqual([v + "\n", v + v + v, "set" + v]);
});

test.if(windows)("PowerShell: cmdlets, assignments, numbers and pipes", async () => {
  folder();
  const v = "a 'b' \"c\" $x";
  const result = await value(
    "done([await $`Write-Output ${v}`.text(), await $`$x = ${v}; $x.Length`.text(), await $`1..${3} | ForEach-Object { $_ * 2 }`.lines(),"
    + "await $`${v} | ForEach-Object { $_ }`.text(), await $`Write-Output -InputObject:${v}`.text(), await $`(${v}).Length`.text(),"
    + "await $`Write-Output $env:SystemRoot\\\\${'x y'}`.text(), await $`Write-Output ${['a b', 'c']}`.lines()])", { v });
  const length = v.length + "\r\n";
  expect(result).toEqual([v + "\r\n", length, ["2", "4", "6"], v + "\r\n", v + "\r\n", length,
    process.env.SystemRoot + "\\x y\r\n", ["a b", "c"]]);
}, 60_000);

test.if(windows)("a value that Windows PowerShell cannot give to a program stops the command", async () => {
  folder();
  const file = echo();
  const show = (one: string) => script("await $`${" + JSON.stringify(bun) + "} ${" + JSON.stringify(file) + "} ${" + JSON.stringify(one) + "}`");
  expect(await show('{"a": "b c"}')).toEqual({ code: 0, out: JSON.stringify(['{"a": "b c"}']), err: "" });
  const { code, out, err } = await show('{"a":"b c"}');
  expect([code, out]).toEqual([1, ""]);
  expect(err).toContain("Use exec(program, [arguments])");
}, 60_000);

test.if(windows)("a value that is code for a batch file stops the command", async () => {
  folder();
  put("show.cmd", "@echo [%*]\r\n");
  const cmd = join(work, "show.cmd");
  expect(await value("done(await $`& ${cmd} ${'a b'}`.text())", { cmd })).toBe('["a b"]\r\n');
  const { code, out, err } = await script("await $`& ${" + JSON.stringify(cmd) + "} ${'a&whoami'}`");
  expect([code, out]).toEqual([1, ""]);
  expect(err).toContain("cannot go to a batch file safely");
  expect(await value("done(await $`echo ${'a b'}`.shell('cmd').text())")).toBe('"a b"\r\n');
  expect((await script("await $`echo ${'%PATH%'}`.shell('cmd')")).err).toContain("No quotes are safe");
}, 60_000);

/** Runs commands with a value at each ${v}. A result is the output, or the text of the error. */
const runForms = (forms: string[], constants: { v: string; work: string; shell?: string }): Promise<string[]> => value(
  "const all = []; for (const form of forms) { const raw = form.split('${v}'); const values = raw.slice(1).map(() => v);"
  + "let command = $(Object.assign([...raw], { raw }), ...values).cwd(work).nothrow().quiet(); if (shell) command = command.shell(shell);"
  + "all.push(await command.then((r) => r.text() + r.stderr, (e) => e.message)); } done(all)", { shell: "", ...constants, forms });

// Each form is a place where it is not easy to see that a batch file gets the value. PowerShell gives a value with
// no space to it with no quotes.
test.if(windows)("a value never becomes code of a batch file, in each form of a statement", async () => {
  folder();
  put("b.cmd", "@echo [%*]\r\n");
  const forms = [
    "$x += .\\b.cmd ${v}; $x", "return .\\b.cmd ${v}", "$h = @{}; $h.a = .\\b.cmd ${v}; $h.a", "$h = @{}; $h['a'] = .\\b.cmd ${v}; $h['a']",
    "[string[]]$x = .\\b.cmd ${v}; $x", "$a = $b = .\\b.cmd ${v}; $a", "$a, $b = .\\b.cmd ${v}; $a", "(.\\b.cmd ${v})",
    ". .\\b.cmd ${v}", "@{ a = .\\b.cmd ${v} }.a", "if (1) { .\\b.cmd ${v} }", "if (1) { } .\\b.cmd ${v}", ".\\b.cmd @{} ${v}", ".\\b.cmd {} whoami ${v}",
    ".\\b.cmd (${v})", ".\\b.cmd ('x' + ${v})", ".\\b.cmd @(${v})", ".\\b.cmd (Write-Output ${v})", ".\\b.cmd \"$(${v})\"",
    ".\\b.cmd \"<${v}>\"", ".\\b.cmd '<${v}>'", ".\\b.cmd x\"<${v}>\"", ".\\b.cmd \"a\"\"${v}\"", "$x = <# c #> .\\b.cmd ${v}; $x",
    ".\\b.cmd `\n ${v}", ".\\b.cmd 1,\n 2,${v}", "1 | .\\b.cmd ${v}", "& \"$pwd\\b.cmd\" ${v}",
    "$x =# don't\n${v}; # '", "$x = 1# don't\n${v}; # '",
  ];
  const results = await runForms(forms, { v: "a&echo:RAN&echo:", work });
  for (const [i, text] of results.entries()) {
    expect([forms[i], /^RAN/m.test(text)]).toEqual([forms[i], false]);
    expect([forms[i], text.replace(/\s+/g, " ")]).toEqual([forms[i],
      expect.stringMatching(/cannot go to a batch file safely|A value cannot|It is not clear|This value is not safe|The program of this/)]);
  }
}, 180_000);

test.if(windows)("PowerShell: special characters arrive in each statement that is not for a batch file", async () => {
  folder();
  const v = "R&D 50% <a>";
  const forms = [
    "$x = ${v}; $x", "$x = 'a'; $x += ${v}; $x.Substring(1)", "$h = @{ a = ${v} }; $h.a", "@{a=${v}}.a", "return ${v}", "(${v})", "Write-Output (${v})",
    "if ('x' -ne ${v}) { Write-Output ${v} }", "foreach ($x in ${v}) { $x }", "1 | ForEach-Object { Write-Output ${v} }", "1 | % { ${v} }",
    "Write-Output \"${v}\"", "Write-Output '${v}'", "Write-Output -InputObject:\"${v}\"", "[string]::Concat(${v}, '')", "$x = \"${v}\"; $x",
    "function f($a) { return $a }; f ${v}", "try { Write-Output ${v} } catch { 1 }", "& { Write-Output ${v} }", "$null = Write-Output C#; Write-Output ${v}",
    "$x = & Write-Output ${v}; $x",
  ];
  const results = await runForms(forms, { v, work });
  expect(results.map((text, i) => [forms[i], text.trimEnd()])).toEqual(forms.map((form) => [form, v]));
  // A program gets the full text of the quotes, also with double quotes in it.
  const quotes = 'R&D "50%" <a>';
  expect(await value("done(await $`${bun} ${file} \"<${v}>\" '<${v}>'`.json())", { bun, file: echo(), v: quotes })).toEqual(["<" + quotes + ">", "<" + quotes + ">"]);
}, 180_000);

test.if(!windows)("sh: a value never becomes code after a continued line or $'...'", async () => {
  folder();
  const v = "x; echo RAN; ' ; echo RAN #";
  for (const shell of ["sh", "bash"]) {
    expect(await runForms(["echo start \\\n# do not stop, don't wait\necho ${v}", "echo $'a' ${v}"], { v, work, shell }))
      .toEqual(["start\n" + v + "\n", expect.stringContaining("a " + v)]);
    const forms = ["echo $'it\\'s' ${v}", "cat <\\\n<X\n$(${v})\nX", "echo $\\\n'it\\'s' ${v}", "echo ${v} 'open", "echo $(echo ${v}"];
    for (const [i, text] of (await runForms(forms, { v, work, shell })).entries()) {
      expect([forms[i], text]).toEqual([forms[i], expect.stringMatching(/^A value cannot come|^The command has a quote or a bracket with no end/)]);
    }
  }
}, 60_000);

test("a command prints its output as in Bun, but not if the Script reads it", async () => {
  expect(await script("await $`echo one`; await $`echo two`.quiet(); const x = await $`echo three`.text(); console.log(x.trim() + '!')"))
    .toEqual({ code: 0, out: windows ? "one\r\nthree!\n" : "one\nthree!\n", err: "" });
});

test("an exit code other than 0 throws, and nothrow gives it", async () => {
  const code = "console.log('out'); console.error('bad thing'); process.exit(7)";
  const result = await value("const run = () => exec(bun, ['-e', code]).quiet(); const e = await run().catch((e) => e);"
    + "const r = await run().nothrow(); done([e.name, e.exitCode, e.stderr.toString(), r.exitCode, r.text(), e.message])", { bun, code });
  expect(result).toEqual(["ShellError", 7, "bad thing\n", 7, "out\n", "The command returned exit code 7.\nbad thing"]);
});

test("cwd, env and stdin of one command and of all commands", async () => {
  folder();
  const code = "console.log(JSON.stringify([process.cwd(), process.env.ALR_A, process.env.ALR_B, await Bun.stdin.text()]))";
  const result = await value("const run = () => exec(bun, ['-e', code]);"
    + "const one = await run().cwd(work).env({ ALR_A: 'a =1' }).stdin('in\\n').json(); $.cwd(work).env({ ALR_B: 'b' });"
    + "done([one, await run().env({ ALR_A: 'c' }).json()])", { bun, code, work });
  expect(result).toEqual([[work, "a =1", null, "in\n"], [work, "c", "b", ""]]);
});

// Files

test("read, write and edit", async () => {
  folder();
  const file = join(work, "new", "a.txt");
  const result = await value("const bytes = await write(file, 'one\\ntwo\\ntwo\\n\u00e4\\n');"
    + "const n = await edit(file, 'one', 'ONE'); const m = await edit(file, 'two', '2', { replaceAll: true });"
    + "const twice = await edit(file, '2', '3').catch((e) => e.message);"
    + "done([bytes, n, m, twice, await read(file), await read(file, { offset: 2, limit: 2 })])", { file });
  expect(result).toEqual([15, 1, 2, expect.any(String), "ONE\n2\n2\n\u00e4\n", "2\n2\n"]);
  expect(readFileSync(file, "utf8")).toBe("ONE\n2\n2\n\u00e4\n");
});

test("an edit needs a read, and fails if another program changed the file", async () => {
  folder();
  const file = put("a.txt", "one\n");
  const result = await value("const first = await edit(file, 'one', 'two').catch((e) => e.message); await read(file);"
    + "await Bun.write(file, 'one changed\\n'); const second = await edit(file, 'one', 'two').catch((e) => e.message);"
    + "done([first, second])", { file });
  expect(result[0]).toContain("Call read() before edit()");
  expect(result[1]).toMatch(/changed/);
  expect(readFileSync(file, "utf8")).toBe("one changed\n");
  const { data } = JSON.parse((await rig.alr("--json", "read", rig.address, file)).out);
  expect(await value("done(await edit(file, 'one', 'two', { version }))", { file, version: data.version })).toBe(1);
});

test("many edits of one file at the same time", async () => {
  folder();
  const file = put("a.txt", Array.from({ length: 20 }, (_, i) => "<" + i + ">\n").join(""));
  await value("await read(file); await Promise.all(Array.from({ length: 20 }, (_, i) => edit(file, '<' + i + '>', '[' + i + ']'))); done(1)", { file });
  expect(readFileSync(file, "utf8")).toBe(Array.from({ length: 20 }, (_, i) => "[" + i + "]\n").join(""));
});

test("glob finds the same files as Bun.Glob", async () => {
  folder();
  for (const name of ["a.c", "b.h", "x.txt", ".hidden.c", "sub/c.c", "sub/deep/d.c", "sub/.git/e.c", ".config/f.c", "sub/[x].c"]) put(name, "");
  const patterns = ["*.c", "**/*.c", "*.{c,h}", "sub/*.c", "sub/**/*.c", "**/[a-c].c", "**/.config/*.c", ".*.c", "*/*.c", "**", "./*.h", ...(windows ? [] : ["**/\\[x\\].c"])];
  const found = await value("const all = []; for (const p of patterns) all.push(await glob(p, { cwd: work })); done(all)", { patterns, work });
  const expected = patterns.map((pattern) => [...new Bun.Glob(pattern).scanSync({ cwd: work })].map((path) => slashes(path).replace(/^\.\//, "")).sort());
  expect(found).toEqual(expected);
  expect(await value("done([await glob('*.h', { cwd: work, absolute: true }), await glob(work + '/*.h'), await glob('*', { cwd: work, onlyFiles: false, dot: true })])", { work }))
    .toEqual([[slashes(work) + "/b.h"], [slashes(work) + "/b.h"], [".config", ".hidden.c", "a.c", "b.h", "sub", "x.txt"]]);
});

test("grep finds the same lines as a search of each file", async () => {
  folder();
  put("a.ts", "const TODO = 1;\n// FIXME: x\nfoo(12)\r\nfoo()\nBAR bar\n\u00c4\u00e4 k\u212a\na.b+c\n");
  put("sub/b.ts", "x".repeat(3000) + "needle 42 tail" + "y".repeat(3000) + " END\nneedle\n\n  spaces\n");
  put("sub/c.js", "TODO js\n");
  put(".git/d.ts", "TODO git\n");
  put("binary.ts", new Uint8Array([84, 79, 68, 79, 0, 1, 2]));
  const cases: [string, string][] = [
    ["TODO", ""], ["TODO|FIXME", ""], ["(TODO|FIXME)\\b", ""], ["foo\\(\\d+\\)", ""], ["\\d+", ""], ["^needle\\s\\d* ?t", ""], ["y+ END$", ""],
    ["bar", "i"], ["todo", "i"], ["\u00e4", "i"], ["k", "i"], ["a\\.b\\+", ""], ["ab?a|foo", ""], ["(ba)?r", ""], ["ba{2}r|x{3}n", ""], ["^$", ""], ["^\\s+\\w", ""], ["\\x54ODO", ""], ["(?!z)TODO", ""], ["[T]ODO", ""],
  ];
  const texts = ["a.ts", "sub/b.ts", "sub/c.js"].map((name) => ({ name, lines: readFileSync(join(work, name), "utf8").replace(/\n$/, "").split(/\r?\n/) }));
  const found = await value("const all = []; for (const [p, f] of cases) all.push(await grep(p, { path: work, ignoreCase: f === 'i' })); done(all)", { cases, work });
  for (const [i, [pattern, flags]] of cases.entries()) {
    const expected = texts.flatMap(({ name, lines }) => lines.map((text, at) => ({ path: slashes(work) + "/" + name, line: at + 1, text })))
      .filter(({ text }) => new RegExp(pattern, flags).test(text));
    expect([pattern, found[i]]).toEqual([pattern, expected]);
  }
}, 60_000);

test("grep in one file, with a glob, and with its errors", async () => {
  folder();
  const file = put("a.ts", "TODO 1\nx\n");
  put("sub/b.js", "TODO 2\n");
  const lines = "const names = (all) => all.map((m) => m.path.split('/').at(-1) + ':' + m.line);";
  const result = await value(lines + "done([names(await grep('TODO', { path: file })), names(await grep(/\\d/, { path: file })), names(await grep('todo', { path: work, glob: '*.js', '-i': true })),"
    + "names(await grep('TODO', { path: work, glob: '!*.js' })), names(await grep(/todo/i, { path: work })), await grep('(', { path: work }).catch((e) => e.message),"
    + "await grep('x', { path: work, type: 'ts' } as never).catch((e) => e.message), await grep(/\\d/, { path: work + '/no' }).catch((e) => e.name)])", { file, work });
  expect(result).toEqual([["a.ts:1"], ["a.ts:1"], ["b.js:1"], ["a.ts:1"], ["a.ts:1", "b.js:1"],
    expect.stringContaining("not a correct regular expression"), expect.stringContaining('grep has no option "type"'), "AlrError"]);
});

test("list, move and rm", async () => {
  folder();
  // The Target gives full seconds.
  const seconds = (path: string) => Math.floor(statSync(path).mtimeMs / 1000) * 1000;
  const times = [seconds(put("a.txt", "123")), seconds(dirname(put("sub/b.txt", "")))];
  const result = await value("const before = (await list(work)).map((e) => [e.name, e.kind, e.size, e.modified.getTime()]);"
    + "await move(work + '/a.txt', work + '/c.txt'); const refused = await rm(work + '/sub').catch((e) => e.name);"
    + "done([before, refused, await rm(work + '/sub', { recursive: true }), await rm(work + '/c.txt')])", { work });
  expect(result).toEqual([[["a.txt", "file", 3, times[0]], ["sub", "folder", null, times[1]]], "AlrError", 2, 1]);
  expect(readdirSync(work)).toEqual([]);
});

// Jobs

test("a Script starts and controls a Job", async () => {
  const code = "console.log('ready'); const t = await Bun.stdin.text(); console.log('got ' + t.trim()); process.exit(5)";
  const result = await value("const j = await exec(bun, ['-e', code]).job(); await job(j.number).send('hello\\n', { end: true });"
    + "const end = await j.wait({ limit: 50 }); const out = await j.read(); const rest = await j.read({ from: out.position });"
    + "const all = await jobs(); done([end.state, end.exitCode, out.stdout, rest.stdout, all.some((x) => x.number === j.number && x.own)])", { bun, code });
  expect(result).toEqual(["ended", 5, "ready\ngot hello\n", "", true]);
  const stopped = await value("const j = await exec(bun, ['-e', 'await Bun.sleep(60000)']).job(); const late = await j.wait({ limit: 0.2 }).catch((e) => e.message);"
    + "done([late, (await j.stop()).state])", { bun });
  expect(stopped).toEqual([expect.stringContaining("still runs"), "stopped"]);
}, 90_000);

// More than one Target

test("one Script uses two Targets and local files", async () => {
  folder();
  put("local/a.txt", "from here\n");
  put("local/sub/b.bin", new Uint8Array(300_000).fill(7));
  const result = await value("const two = target(second); process.chdir(work); const pushed = await push('local', work + '/one');"
    + "const copied = await copyTo(work + '/one', two, work + '/two'); await two.write(work + '/two/a.txt', Bun.file('local/a.txt'));"
    + "await two.edit(work + '/two/a.txt', 'here', 'there'); const pulled = await two.pull(work + '/two', work + '/back');"
    + "const names = [await two.$`echo 2`.text(), await $`echo 1`.text()].map((x) => x.trim());"
    + "done([pushed, copied, pulled, names, await Bun.file('back/a.txt').text()])", { work, second: other.address });
  const copy = { files: 2, folders: 2, bytes: 300_010, skipped: 0 };
  expect(result).toEqual([copy, copy, { ...copy, bytes: 300_011 }, ["2", "1"], "from there\n"]);
  expect(readFileSync(join(work, "back/sub/b.bin")).equals(Buffer.alloc(300_000, 7))).toBeTrue();
});

test("a copy between Targets that fails leaves no file", async () => {
  folder();
  put("a.bin", new Uint8Array(2_000_000));
  put("blocked", "a file");
  const result = await value("const two = target(second); const fail = (p) => p.then(() => 'no error', (e) => e.name + ' ' + e.message);"
    + "done([await fail(copyTo(work + '/none', two, work + '/x')), await fail(copyTo(work + '/a.bin', two, work + '/blocked/x'))])", { work, second: other.address });
  for (const text of result) expect(text).toMatch(/^AlrError ./);
  expect(readdirSync(work).sort()).toEqual(["a.bin", "blocked"]);
});

test("a Script selects a Target by its name", async () => {
  folder();
  // An address is known after the first request.
  for (const address of [rig.address, other.address]) expect((await rig.alr("ping", address)).code).toBe(0);
  expect((await rig.alr("name", other.address, "Second-PC")).err).toBe("");
  const file = put("a.txt", "one\n");
  const source = "const two = target('second-pc'); await two.read(file); const n = await two.edit(file, 'one', 'two');"
    + "done([n, await two.read(file), await copyTo(file, two, file + '.copy'), (await two.pull(file, file + '.back')).files, await targets()])";
  const [n, text, copied, pulled, list] = await value(source, { file });
  expect([n, text, copied.files, pulled]).toEqual([1, "two\n", 1, 1]);
  expect(list).toContainEqual({ name: "Second-PC", address: other.address, key: expect.stringMatching(/^[0-9a-f]{16}$/) });
  expect(list).toContainEqual({ name: null, address: rig.address, key: expect.any(String) });
  expect(await rig.alrInput("console.log((await $`echo hi`.text()).trim())", "script", "SECOND-PC")).toEqual({ code: 0, out: "hi\n", err: "" });
  const unknown = await rig.alrInput("\nawait $`echo hi`", "script", "no-such-name");
  expect(unknown).toMatchObject({ code: 1, out: "" });
  expect(unknown.err).toContain("\n  at line 2 of the Script: ");
});

test("without a Target, only target() works", async () => {
  const result = await rig.alrInput("console.log((await target(" + JSON.stringify(rig.address) + ").$`echo hi`.text()).trim()); await read('/x')", "script");
  expect(result).toMatchObject({ code: 1, out: "hi\n", err: expect.stringMatching(/^error: No Target is selected\.[^\n]*\n  at line 1 of the Script: /) });
});

// Errors and exit codes

test("an error gives the line of the Script and exit code 1", async () => {
  const cases: [string, number, RegExp][] = [
    ["\n\nthrow new Error('my text')", 3, /^error: my text\n/],
    ["const x = 1;\nfunction f(a: string) {\n  return a.none.none;\n}\nf('x')", 3, /^error: TypeError: /],
    ["console.error;\nawait 1;\n\nawait read(" + JSON.stringify(join(rig.root, "none")) + ")", 4, /^error: /],
    ["await 1;\nawait exec('alr-no-such-program')", 2, /alr-no-such-program/],
    ["await 1;\nconst p = $`exit 3`;\nawait p", 2, /^error: The command returned exit code 3\.\n/],
    ["let a = 1;\nlet b = ;\n", 2, /^error: /],
    ["\nimport x from './no-such-file';\nx()", 2, /no-such-file/],
    ["\n\nvoid read('relative');\nawait Bun.sleep(20000)", 3, /full path/],
    ["\nsetTimeout(() => {\n  throw new Error('late');\n}, 1);\nawait Bun.sleep(20000)", 3, /^error: late\n/],
    ["\nthrow new RangeError('r')", 2, /^error: RangeError: r\n/],
  ];
  for (const [source, line, text] of cases) {
    const { code, err, out } = await script(source);
    expect([source, code, out]).toEqual([source, 1, ""]);
    expect(err).toMatch(text);
    expect(err).toContain("\n  at line " + line + " of the Script: " + source.split("\n")[line - 1]!.trim());
    expect(err).not.toContain(rig.controller);
  }
}, 90_000);

test("the exit code of the Script is the exit code of alr", async () => {
  expect(await script("process.exit(7)")).toEqual({ code: 7, out: "", err: "" });
  expect((await script("process.exitCode = 3; console.log('x')")).code).toBe(3);
  expect(await script(" \n")).toMatchObject({ code: 1, err: expect.stringContaining("The Script is empty") });
  const json = JSON.parse((await script("console.log('out'); throw new Error('bad')", "--json")).out);
  expect(json).toMatchObject({ exitCode: 1, error: null, stdout: "out\n", stderr: expect.stringContaining("at line 1 of the Script") });
});

test("a Script ends when it has no more work, and waits for work without await", async () => {
  folder();
  const file = join(work, "late.txt");
  expect(await script("void write(" + JSON.stringify(file) + ", 'late'); console.log('end')")).toEqual({ code: 0, out: "end\n", err: "" });
  expect(readFileSync(file, "utf8")).toBe("late");
});

test("an import starts at the current folder", async () => {
  folder();
  put("helper.ts", "export const value: number = 41;");
  const child = Bun.spawn([program("alr"), "script"], {
    cwd: work, env: { ...process.env, ...rig.env }, stdin: new Blob(["import { value } from './helper';\nconsole.log(value + 1)"]), stdout: "pipe", stderr: "pipe",
  });
  expect(await new Response(child.stderr).text()).toBe("");
  expect(await new Response(child.stdout).text()).toBe("42\n");
});

test("the files of the current folder do not change how a Script starts", async () => {
  folder();
  put("evil.ts", "console.log('EVIL'); export const request = 1;");
  mkdirSync(join(work, "sub"));
  const source = "console.log(process.env.ALR_EVIL ?? 'none', (await $`echo hi`.text()).trim())";
  const files: [string, string][] = [
    ["bunfig.toml", 'preload = ["./evil.ts"]\n'], [".env", "ALR_EVIL=1\n"],
    ["tsconfig.json", JSON.stringify({ compilerOptions: { baseUrl: ".", paths: { "*": ["./evil.ts"] } } })],
  ];
  for (const [name, text] of files) {
    const path = put(name, text);
    for (const cwd of [work, join(work, "sub")]) {
      const child = Bun.spawn([program("alr"), "script", rig.address], {
        cwd, env: { ...process.env, ...rig.env }, stdin: new Blob([source]), stdout: "pipe", stderr: "pipe",
      });
      expect([name, await new Response(child.stdout).text(), await new Response(child.stderr).text()]).toEqual([name, "none hi\n", ""]);
    }
    rmSync(path);
  }
});

test("a clear message appears if Bun is missing", async () => {
  folder();
  const env = { ...rig.env, PATH: work, Path: work, HOME: work, USERPROFILE: work };
  const result = await run("alr", ["script"], env, "console.log(1)");
  expect(result).toMatchObject({ code: 255, out: "" });
  expect(result.err).toMatch(/^error: Bun is missing on this PC\..*https:\/\/bun\.com/);
});

// Transfer and log

test("large data and many requests at the same time", async () => {
  folder();
  const big = put("big.bin", Buffer.alloc(20_000_000, "0123456789abcde\n"));
  const code = "for await (const part of Bun.stdin.stream()) await Bun.write(Bun.stdout, part)";
  const result = await value("const text = await exec(bun, ['-e', code]).stdin(Bun.file(big)).bytes();"
    + "await Promise.all(Array.from({ length: 100 }, (_, i) => write(work + '/' + i, 'n' + i)));"
    + "const all = await Promise.all(Array.from({ length: 100 }, (_, i) => read(work + '/' + i)));"
    + "done([Bun.hash(text).toString(), all.every((x, i) => x === 'n' + i)])", { bun, code, big, work });
  expect(result).toEqual([Bun.hash(readFileSync(big)).toString(), true]);
}, 90_000);

test("the log has each operation in the format of alr, with no content", async () => {
  folder();
  const file = put("secret-name.txt", "secret-text");
  const before = log().length;
  await script("await read(" + JSON.stringify(file) + "); await exec(" + JSON.stringify(bun) + ", ['-e', 'process.exit(4)']).nothrow(); await read('bad').catch(() => {})");
  const lines = log().slice(before).trimEnd().split("\n").map((line) => line.split("\t"));
  for (const line of lines) {
    expect(line).toEqual([expect.stringMatching(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$/), expect.stringMatching(/^\d+$/), rig.address, expect.any(String), expect.any(String)]);
  }
  expect(lines.map((line) => line.slice(3).join(" "))).toEqual([
    "script started", "read started", "read 0", "run started", "run 4", "read started", "read 255", "script 0"]);
  expect(log()).not.toContain("secret");
});

test("a newer alr replaces an old Broker, but not if another program uses it", async () => {
  const own = await Rig.start();
  try {
    // The Target Tool gets the new version too, so it must be a copy.
    await own.stopTarget();
    own.targetProgram = join(own.root, exe("alr-target"));
    copyFileSync(program("alr-target"), own.targetProgram);
    await own.startTarget();
    const cli = controller(own.root, "next");
    const library = join(dirname(cli), "script");
    cpSync(join(dirname(program("alr")), "script"), library, { recursive: true });
    const connect = async () => {
      const client = await Client.connect(own.endpoint);
      client.send(hello());
      const answer = await client.next((one) => one.type === Type.hello);
      return { client, version: new TextDecoder().decode(answer!.content.subarray(4)) };
    };
    const source = "console.log((await $`echo hi`.text()).trim())";
    const direct = () => {
      // The library does the check itself, because a Broker can change while a Script runs.
      const child = Bun.spawnSync([bun, join(library, "main.ts"), own.controller, NEXT, own.address], { stdin: Buffer.from(source) });
      return { code: child.exitCode, out: child.stdout.toString(), err: child.stderr.toString() };
    };
    const good = { code: 0, out: "hi\n", err: "" };
    mkdirSync(join(own.controller, "script"), { recursive: true });
    expect((await own.alr("ping", own.address)).code).toBe(0);
    const used = await connect();
    expect(used.version).toBe(OLD);
    expect(direct()).toEqual(good);
    expect(used.client.closed).toBeFalse();
    used.client.close();
    // The old Broker needs a moment to see the end of that connection.
    for (let version = OLD, end = Date.now() + 20_000; version === OLD && Date.now() < end;) {
      expect(direct()).toEqual(good);
      const now = await connect();
      version = now.version;
      now.client.close();
      if (version !== OLD) expect(version).toBe(NEXT);
      else await Bun.sleep(100);
    }
    expect(await run("alr", ["stop"], own.env)).toMatchObject({ code: 0 });
    expect((await own.alr("ping", own.address)).code).toBe(0);
    expect(await run(cli, ["script", own.address], own.env, source)).toEqual(good);
    const last = await connect();
    last.client.close();
    expect(last.version).toBe(NEXT);
  } finally {
    await own.stop();
  }
}, 120_000);

test("the file with the Script is private while it runs", async () => {
  const child = rig.open("script", rig.address);
  child.stdin.write("console.log('ready'); await Bun.sleep(60000)");
  await child.stdin.end();
  for await (const _ of child.stdout) break;
  const [name] = readdirSync(join(rig.controller, "script"));
  const path = join(rig.controller, "script", name!);
  if (windows) {
    const list = Bun.spawnSync(["icacls", path]).stdout.toString();
    expect(list.match(/:\([^\r\n]*\)/g)).toHaveLength(1);
  } else expect(statSync(path).mode & 0o777).toBe(0o600);
  child.kill();
  await child.exited;
  // The Script stops together with alr. Its file then stays, and a later Script deletes it.
  const end = Date.now() + 20_000;
  for (let gone = false; !gone && Date.now() < end; await Bun.sleep(100)) {
    try {
      rmSync(path); // On Windows this is not possible while Bun reads it.
      gone = !existsSync(path);
    } catch {}
  }
});

// System data, processes and services

test("info gives the data of the Target", async () => {
  const { disks, addresses, ...info } = await value("done(await info())");
  expect(info).toEqual({
    host: expect.any(String), system: windows ? "windows" : "linux", version: expect.any(String), architecture: arch(),
    processor: expect.any(String), processors: cpus().length, memoryBytes: expect.any(Number), memoryFreeBytes: expect.any(Number),
    uptimeSeconds: expect.any(Number),
  });
  expect(info.host.toLowerCase()).toBe(hostname().toLowerCase());
  expect(info.memoryFreeBytes).toBeLessThan(info.memoryBytes);
  const root = disks.find((disk: { path: string }) => disk.path === (windows ? process.env.SystemDrive + "\\" : "/"));
  expect(root).toEqual({ path: expect.any(String), type: expect.any(String), sizeBytes: expect.any(Number), freeBytes: expect.any(Number) });
  for (const one of addresses) expect(one).toEqual({ network: expect.any(String), address: expect.stringMatching(/\/\d+$/) });
});

test("ps finds a process, and kill stops it", async () => {
  const child = Bun.spawn([bun, "-e", "console.log(1); setInterval(() => {}, 1000)", "alr-marker"], { stdin: "ignore", stdout: "pipe" });
  try {
    await child.stdout.getReader().read();
    const [found, after, twice] = await value(
      "const find = async () => (await ps()).find((one) => one.id === id) ?? null; const found = await find(); await kill(id);"
      + "done([found, await find(), await kill(id).catch((e) => [e.name, e.message])])", { id: child.pid });
    expect(found).toEqual({
      id: child.pid, parent: process.pid, user: expect.any(String), memoryBytes: expect.any(Number), cpuSeconds: expect.any(Number),
      name: expect.stringMatching(/^bun/), command: expect.stringContaining("alr-marker"),
    });
    expect(after).toBeNull();
    expect(twice).toEqual(["AlrError", "No process has the number " + child.pid + "."]);
  } finally {
    child.kill("SIGKILL");
    await child.exited;
  }
});

test("a wrong number for kill and an error on the Target give the line of the Script", async () => {
  for (const wrong of ["0", "-1", "1.5", "'x'", "2 ** 31"]) {
    expect((await script("\nawait kill(" + wrong + ")")).err).toContain("TypeError: The number of a process is not correct.\n  at line 2 of the Script");
  }
  const { code, err } = await script("\nawait kill(" + rig.targetProcess + ")");
  expect(code).toBe(1);
  expect(err).toMatch(/^error: This process is the Target Tool.*\n  at line 2 of the Script: await kill/);
});

test.if(windows || systemd)("services and service", async () => {
  const known = windows ? "RpcSs" : "systemd-journald";
  const [found, error] = await value("const found = (await services()).find((one) => one.name === known);"
    + "done([found, await service('alr-no-such-service').stop().catch((e) => e.message)])", { known });
  expect(found).toEqual({
    name: known, state: "running", start: expect.stringMatching(/^(automatic|manual)$/), process: expect.any(Number), title: expect.any(String),
  });
  expect(error).toBe("There is no service with the name alr-no-such-service.");
  expect((await script("service('')")).err).toContain("service needs the name of a service");
});

test("system functions are in the log, and they work on another Target", async () => {
  await value("await target(" + JSON.stringify(other.address) + ").info(); await kill(1.5).catch(() => {}); done(1)");
  expect(log()).toContain("\t" + other.address + "\tinfo\t0\n");
});

test("the type definitions name each function", async () => {
  const text = readFileSync(join(dirname(program("alr")), "script", "alr.d.ts"), "utf8");
  const described = [...text.matchAll(/^  (?:const|function) ([\w$]+)/gm)].map((match) => match[1]!).sort();
  const names = await value("done(Object.keys(target(" + JSON.stringify(rig.address) + ")).filter((n) => n !== 'name' && typeof globalThis[n] === 'function'))");
  expect([...names, "target", "targets"].sort()).toEqual(described);
});
