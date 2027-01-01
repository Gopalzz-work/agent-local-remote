# Agent Local Remote

A Claude Code plugin that lets your AI agent work on another PC on your local network as if it were this PC. The other PC (the **Target**) can run Windows or Linux, and it can be a Raspberry Pi 5. You give the agent an IP address or a name. The agent then runs commands, edits and copies files, follows long builds and controls services there.

[GLOSSARY.md](GLOSSARY.md) explains the terms.

## Read this first: access is full control

- **Access to a Target is full control of it.** The agent works with administrator rights on Windows, and it can be root on Linux. A mistake of the agent can delete data or stop the PC. Make a backup, and use a test PC for work that you do not trust.
- **The Tools Password gives this access to each person who knows it.** Use a long one, a different one for each Target, and do not use your account password. `alr` does not save it on your PC.
- **Each program in your account on this PC can use the Targets too**, because the key of this PC has no password. Remove a lost or stolen PC from the list of each Target.
- **You type passwords only in a window or at the Target.** The agent must never ask for one in the chat. Do not give it one.
- **Scripts of the agent run on this PC too**, with your rights.

## What you need

- This PC (the Controller): Windows on x86-64 with Claude Code and [Git for Windows](https://git-scm.com). [Bun](https://bun.com) is necessary only for Scripts, which make the agent faster.
- Target: Windows 10 1809 or later, Windows 11, or Linux with systemd, on x86-64. Linux also on ARM64. A Target needs no other software and no internet.
- Both PCs are in the same local network.

## Install

In a terminal:

```
claude plugin marketplace add Gopalzz-work/agent-local-remote
claude plugin install alr@agent-local-remote
```

The first `alr` command of the agent downloads the programs from the release on GitHub. The plugin contains their SHA-256 hash and refuses a file with another hash. The programs are in `%LOCALAPPDATA%\alr\programs`. With no internet, copy the archive of the release to a folder and set `ALR_DOWNLOAD_URL`, for example to `file:///D:/alr`.

## Set up a Target

Do this one time for each Target. Ask your agent, for example: "Set up the PC 192.168.1.20 as a Target."

- **Linux with an SSH server**: a window opens on this PC. You type the SSH password, the sudo password and a new Tools Password there. The window first shows the address and the key files that `ssh` uses. If they are not correct, press Ctrl+C. Compare the key of the PC when `ssh` shows it.
- **Windows, or no SSH**: the agent makes a folder, the Setup Kit. Take it to the Target and run the setup there:
  - Windows, in PowerShell as administrator: `powershell -ExecutionPolicy Bypass -File setup.ps1`
  - Linux: `sudo sh setup.sh`

The setup asks for a new Tools Password (12 characters or more), installs a service, opens TCP port 47820 in the firewall for the local network, and shows the IP address. Give the address to your agent. A window then asks for the Tools Password one time.

A second PC connects in the same way: install the plugin there and type the Tools Password. Details for Linux are in [docs/setup-linux.md](docs/setup-linux.md), and for Windows in `Get-Help .\setup.ps1 -Full`.

## Risks that you must know

- **The Target Tool has full rights and is always open on the network.** A defect in its login could give an attacker the PC. It accepts only addresses of the networks of the Target.
- **A VPN or a virtual network counts as a local network.** If the Target is in a VPN, each PC in that VPN can try to log in.
- **Updates have no signature.** Each Controller with access updates the Target Tool automatically if its own version is newer. These things protect an update: only a Controller with access can send it, the connection is encrypted and each side checks the key of the other one, the Target refuses a version that is not newer, and a hash finds a damaged file. But nothing proves who made the program. So each Controller with access can install a program that runs with system rights (root on Linux).
- **The hash of the download protects you only as much as this repo.** A person who can change the repo can change both. Build from source if you do not want to trust it.
- **`alr kill` and `alr service` have system rights on Windows**, also when the account of the setup is not an administrator. So the agent can stop processes and control services that this account cannot. On Linux they have root rights.
- **Each PC in the local network can block new Controllers.** After 5 wrong passwords, the Target refuses all new Controllers for 1 minute, then longer, up to 1 day. A PC can repeat this and keep the delay active. Controllers that already have access are not affected, because they use their key and no password. To end the delay, find that PC and disconnect it. Then set a new Tools Password: run the setup again at the Target with `-NewPassword` (Windows) or `--new-password` (Linux). A Controller with access can also do it: ask the agent to change the Tools Password.
- **A removed Controller had full control.** The removal shows its Jobs that still run. They continue, unless you tell the agent to stop them too (`--stop-jobs`). A program that it installed stays. If you do not trust that PC, also change the Tools Password and examine the Target.
- **Other accounts of the Target** can possibly read the text of a command while it runs. A variable of `--env` is not in it, but it is visible on this PC while `alr` runs.
- **False Target**: if you type the Tools Password for a false PC, that PC cannot see it, but can try to guess it later. A long password prevents this. Be careful when the window warns about a different PC.
- **Rights of the agent**: commands and operations on files use the account of the person who did the setup of the Target. The agent can also select root on a Linux Target (`--root`). On a Windows Target, an administrator has administrator rights there.

- **Links on a Windows Target**: if an administrator did the setup, operations on files do not follow a junction that a program without administrator rights made. So such a program cannot lead the agent to files of the system. Commands (`alr run`) still follow it. Microsoft promises this only for junctions. In the **developer mode** of Windows, each program can also make symbolic links, and an older Windows version can possibly follow them. Turn off the developer mode on a Target with programs or accounts that you do not trust.

## Present limits

- No screen, mouse or keyboard control, and no full-screen terminal programs such as `vim`.
- The Controller is only Windows. The agent needs the Bash tool, not only PowerShell.
- No Target outside the local network, and no automatic search for Targets.
- Linux Targets need systemd and a local account. The setup changes the firewalls ufw and firewalld only.
- When nobody is logged in on a Windows Target, network drives and some saved passwords are not available to commands and to operations on files. When an administrator is logged in, network drives usually have no drive letter there, but their full path (`\\server\share`) can work.
- On a Windows Target with an administrator account, operations on files also refuse good junctions that a program without administrator rights made, for example the ones of `pnpm` in `node_modules`. Use the real path, or `alr run`. If Windows is too old for this protection, all operations on files give an error: install the updates of Windows.
- An operation on files that hangs, for example on a network drive, stops the operations on files of all Controllers on that Target. It ends 30 seconds after you stop it.
- On a Linux Target, do not use `--root` for a folder that other programs or accounts can change. During a copy of a folder, such a program can lead root to another folder.
- If a copy to a Linux folder on NFS or FAT ends by force, a file `.alr-*.tmp` can stay there. You can delete it when no copy runs.
- Jobs do not continue after a restart of the Target.
- A Target that does not exist any more cannot be removed from the list of this PC with a command.
- A Target keeps the last 32 Jobs that ended. A new Job deletes the oldest one, with its output and exit code. At most 32 Jobs run at the same time.
- At most 4 copies of each Controller run at the same time on one Target. A copy has no size limit.
- The old and the new text of one edit have 128 KB together at most. The file has 16 MB at most.
- The file with the full output of a command is on this PC, and the first `alr` command after 1 day deletes it.
- It was tested on one PC and in automatic tests, but not yet on a Raspberry Pi, on Windows 10, or between two real PCs.

## See and control what happens

- Log of the agent on this PC, 30 days: `%LOCALAPPDATA%\alr\log`. It has the time, Target, operation and exit code, but no contents.
- Ask the agent to show or remove the Controllers of a Target, or to change the Tools Password. It does this only when you ask.

## Remove

1. **A Target**: ask the agent to remove it. This deletes the access of this PC. If no other PC has access, it also deletes the service, its settings, all Jobs and the firewall rule. You can do the same at the Target: `setup.ps1 -Remove` (Windows, as administrator) or `sudo sh setup.sh --remove` (Linux). Do this before step 2, or the Target Tool stays there.
2. **This PC**: `claude plugin uninstall alr@agent-local-remote`. Then stop `alr-broker.exe` in the Task Manager, or wait 30 minutes, and delete the folder `%LOCALAPPDATA%\alr`. It has the programs, the key of this PC, the list of Targets, the log and saved output.

## Build from source

You need CMake 3.25 or later, Visual Studio with C++, Perl and NASM (Strawberry Perl has both).

```
cmake --workflow --preset windows-release
```

Set the environment variable `ALR_PROGRAMS_DIR` to the full path of `build/windows-release/bin/Release` and start Claude Code again. The plugin then uses this folder and downloads nothing.

One build has the Target Tool only for its own system. For Linux Targets, build the preset `linux-release` in Alpine Linux and copy `alr-target` to `kit/linux-x64` or `kit/linux-arm64` in that folder. [docs/releases.md](docs/releases.md) explains how a release is made.

## License

LGPL-3.0. The programs contain OpenSSL (Apache-2.0), LZ4 (BSD-2-Clause) and, on Linux, musl (MIT). The folder `licenses` of a release has all texts.
