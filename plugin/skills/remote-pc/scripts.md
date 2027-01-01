# Scripts

`alr script [<target>] <<'EOF'` runs JavaScript or TypeScript in Bun on this PC. Keep the quotes of `'EOF'`, or the Bash tool changes `$` and backquotes. The names work on the Target. `Bun.file`, `Bun.write` and `Bun.$` work on this PC. Bun does not load `.env`, `bunfig.toml` and `tsconfig.json` of the current folder, because they could be from another person.

If alr says that Bun is missing, tell the person to install it from https://bun.com. All other commands work without it.

Each function with its options is in one file. Read it when a function below is not sufficient:

```bash
cat "$(alr --folder)/script/alr.d.ts"
```

| Use | Functions |
|---|---|
| Commands | `$`, `exec(program, [args])`, `job(number)`, `jobs()` |
| Files | `read`, `write`, `edit`, `glob`, `grep`, `list`, `move`, `rm` |
| Copies | `push(local, path)`, `pull(path, local)`, `copyTo(path, target("other"), path)` |
| System | `info()`, `ps()`, `kill(id)`, `services()`, `service(name)` |
| Targets | `target("name")` has the same functions for another Target. `targets()` lists the known ones |

## Commands

- `$` prints its output. `.text()`, `.json()`, `.lines()` and `.quiet()` do not. An exit code other than 0 throws. `.nothrow()` stops this.
- Write `${value}` with no quotes around it: alr adds the correct ones for the shell. If the place of a value is not clear, the command does not run. Then use `exec(program, [args])`, which is always exact.
- On Windows, a value with `" & | < > ^ %` or a line end cannot go to a `.bat` or `.cmd` file (npm is one), because cmd would run a part of it. `exec` does not start such a file. Use `.env({ NAME: value })` and let the program read the variable.
- `C:\dir\${x}` is not a value in JavaScript. Write `C:/dir/${x}`.
- Options come after the command: ``await $`make`.cwd("/home/me/app").env({ CI: "1" }).root()``.
- Start long work with `.job()`. It continues after the Script:

```js
const build = await $`make -j4`.cwd("/home/me/app").job();
console.log("Job", build.number);
const end = await build.wait({ limit: 100 });   // it throws after 100 s, and the Job continues
```

- A command that passes its limit (120 s, or `.limit(seconds)`) becomes a Job and throws a LongCommandError with `job`, `position`, `stdout` and `stderr`. It still runs. Continue with `error.job.read({ from: error.position, follow: true })`.

## Files

- `edit` needs a `read` or `write` of the same file earlier in the Script, or `{ version }` from `alr read`.
- `glob("**/*.c", { cwd })`: `*.c` alone finds only files in `cwd`, not in the folders below it.
- `grep(/expression/, { path, glob })` returns `{ path, line, text }`. It also searches node_modules. An expression with no fixed text, such as `/\d+/`, transfers each file.
- Each of these functions has the option `root` for a Linux Target, for example `write(path, text, { root: true })`. In `copyTo`, `root` is for the first Target and `otherRoot` for the second one.
- At most 4 copies at the same time on one Target. The old and the new text of an `edit` have 128 KB together at most.

## Results

Print only what you need: the output limit of alr applies to the Script as a whole. An error gives exit code 1, and stderr has the text and the line of the Script. 255 is an error of alr itself. The steps before the error are done, so look at the state before you run the Script again.

```bash
alr script <<'EOF'
const [a, b] = [target("build-pc"), target("pi")];
const versions = await Promise.all([a, b].map((one) => one.$`node --version`.nothrow().text()));
console.log(versions);
await a.copyTo("C:/src/app/dist", b, "/home/me/dist");
EOF
```
