---
name: remote-pc
description: Work on another PC on the local network with the `alr` command, as if it were this PC. Use when the person gives an IP address or the name of a Windows or Linux PC (also a Raspberry Pi) to work on, wants to set up such a PC or control its access, or when an `alr` command fails.
---

# Work on another PC with alr

This PC is the **Controller**. The other PC is a **Target**: an IP address, `address:port`, or a name. Commands and operations on files use the account of the person who did the setup of the Target. On Windows an administrator has administrator rights there. On Linux, `--root` gives root rights.

Run `alr` in the Bash tool. The first use downloads the programs. If alr reports a wrong SHA-256 hash, stop and tell the person: the file is damaged or false.

## Start

1. `alr targets` shows the known Targets. `alr ping <target>` tests one.
2. If the error says `Use alr connect`, run `alr connect <target>` with a tool time limit of 6 minutes, and tell the person to type the Tools Password in the window that opens. Read [setup.md](setup.md) first if the error says that a **different PC** answers.
3. If nothing answers at a new address, the PC probably needs a setup: read [setup.md](setup.md).
4. `alr info <target>` gives the system, so that you select the correct commands. The start is complete when it prints a table.

## Commands

```bash
alr run 192.168.1.20 'cd ~/app && git status'           # one argument: the text for the shell of the Target
alr run build-pc --cwd C:/src/app --env CI=1 'npm test'
alr run build-pc --exec git log --format='%h %s'        # no shell: each argument arrives with no change
alr run pi --root 'apt-get install -y ninja-build'
alr run pi --stdin --shell sh 'cat > /tmp/a' < a.txt
```

- The shell is PowerShell 5.1 on Windows and `bash` on Linux. `--shell cmd`, `pwsh` or `sh` selects another one. Each command starts in the home folder with a new shell.
- `--exec` finds a program by its name only in PATH, not in the folder of `--cwd`. Write `./tool` or `.\tool.exe` for a program there.
- Use single quotes, or the Bash tool changes `$` before alr sees it.
- Write a path on this PC as `C:/dir/file` or as a relative path. `/c/dir` does not work. Paths of the Target are always full paths.
- **Password for a command**: other accounts can possibly read the text of a command while it runs. Use a Script with `.env()`, or `--stdin`. `--env` hides the value on the Target, but not on this PC.
- **Exit code**: the one of the remote command. 255 is an error of alr itself, unless the last line on stderr starts with `note: The command returned`.
- **Long output** is cut in the middle, and a line names the file with the full text. Read that file in the next hours: the first alr command after 1 day deletes it. Or put `--full` before the command: `alr --full ps pi | grep node`. `alr --json <command> ...` gives one JSON object. For `ps`, `services`, `list`, `find`, `search`, `targets`, `controllers` and `job list`, its `data` has the complete list as an array of objects: `alr --json ps pi | jq '.data.processes[] | select(.name == "node")'`. The arrays are `processes`, `services`, `entries` (list and find), `matches`, `targets`, `controllers` and `jobs`.
- alr shows `?` for each control character in names, lists and errors of a Target. If the exact name is important, use `list` or `glob` in a Script. The output of a command and the content of a file do not change.
- Independent commands can run at the same time.

## Jobs: work that is longer than 2 minutes

A **Job** continues when the connection or your tool call ends. Start each long build, test or installation as one:

```bash
alr job start pi --cwd /home/me/app 'make -j4'    # prints the number, for example 5
alr job wait pi 5 --limit 100                    # exit code of the Job, or an error when the limit passes
alr job read pi 5                                # the output and a position. Continue with --from <position>
alr job send pi 5 'yes'                          # one line of input. --end closes the input
```

- `alr job list` also shows who started each Job. Before you use `alr job stop` on a Job of another Controller, ask the person.
- The Target keeps the last 32 Jobs that ended. A new Job deletes the oldest one, with its output and exit code. So read the results that you need before you start many Jobs.
- A program that reads all its input waits until `--end`.
- **A command of `alr run` that runs longer than 2 minutes becomes a Job.** alr then ends with exit code 255 and `error: The command still runs after 120 s. It is now Job 5.` This is not a failure. The command continues, so do not start it again. Use the `alr job read` line in the message to follow it.
- `alr run <target> --limit <seconds> ...` changes the 2 minutes. The time limit of your Bash tool must be longer than this limit, but its default is also 2 minutes. So give the tool 3 minutes, or use `--limit 100`. If the tool stops `alr run` first, the command stops too.
- A `note:` that the command cannot become a Job means: it continues, but it stops if alr or the connection stops. This occurs while 32 Jobs run, or while `--stdin` still sends.
- Copies are not Jobs: run a large one in the background. At most 4 copies of this PC run at the same time on one Target. alr refuses the next one.

## Files

```bash
alr read pi /etc/hosts --lines 1-40                          # stderr has the version, for the edit
alr edit pi /etc/hosts --version 3f2a90c1d4e5b687 --old 'old text' --new 'new text' --root
alr write pi /home/me/a.txt < a.txt                          # the full content from standard input
alr find pi /home/me/app '*.{c,h}'                           # at each depth
alr search pi /home/me/app 'fixed text' --files '*.c'         # not a regular expression
alr push pi ./dist /home/me/dist --executable '*.sh'
alr pull pi /home/me/app/log ./log
```

- An edit needs the version from `alr read`, or from the last `alr edit` or `alr write`. If the file changed after that, the edit fails: read it again. `--old-file` and `--new-file` take long texts from files on this PC. The old and the new text together have 128 KB at most. For more, use `alr write` or `alr push`.
- For `push`, `pull` and `move`, the last path is the **full new path**, not the folder above it.
- Links are not copied. A `note:` on stderr means that the result is not complete.
- `alr list`, `alr move` and `alr delete <target> <path> [--folder]` do the rest.
- **Files of the system on Linux**: all of these commands have only the rights of the person, as `alr run`. If the error says that the system does not permit the access, put `--root` at the end: `alr write pi /etc/app.conf --root < app.conf`. New files then belong to root. Do not use `--root` in a folder that other accounts can change, because a link there can lead to each file.
- **Junctions on Windows**: if the error says that a program without administrator rights made a junction or a link in the path, alr does not follow it. This is a protection and not a missing file. `pnpm` makes such junctions in `node_modules`. Use the real path, or `alr run`, but only if you know where the link leads: `alr run <target> '(Get-Item <link>).Target'`.
- Network drives of a Windows Target often work only with their full path (`//server/share/file`), and only while the person is logged in there.

## Scripts: many steps in one call

For 3 or more steps, for decisions between steps, or for two Targets, send one JavaScript **Script**. It needs fewer calls and has no quote problems. Read [scripts.md](scripts.md) before the first one.

```bash
alr script pi <<'EOF'
const text = await read("/etc/app.conf");
if (!text.includes("port=80")) {
  await edit("/etc/app.conf", "port=8080", "port=80", { root: true });
  await service("app").restart();
}
console.log(await $`systemctl status app`.nothrow().text());
EOF
```

## Processes and services

`alr ps`, `alr kill <target> <process id>`, `alr services`, and `alr service <target> start|stop|restart <name>`. `alr kill` stops one process, not its children. `alr kill` and `alr service` have system rights (root on Linux), also when the account of the setup is not an administrator. So Windows does not refuse a wrong process or service: check the number or the name first.

## Access: only when the person asks

Use `alr controllers <target> --remove`, `alr password` and `alr remove` **only when the person asks for exactly this operation**. Never use them to repair a connection, to clean up, or as a step of another task. `alr controllers <target>` with no option only shows the list and is always permitted.

Before `alr remove`, run `alr controllers <target>`. If this Controller is the only one, tell the person that the Target Tool, its settings and all Jobs will be deleted too, and that a new setup at the Target is then necessary.

Both removals print the Jobs of the removed Controller that still run. They continue. `--stop-jobs` at the end of the command stops them with their child processes. Use it only if the person wants this. If you did not use it, show the list to the person. After `alr remove`, this PC cannot stop its Jobs, so look at `alr job list <target>` and ask the person before it. `alr job stop` stops a Job with an `unknown Controller`. `--stop-jobs` does not.

The person types a password only in the window. Never ask for it in the chat.
