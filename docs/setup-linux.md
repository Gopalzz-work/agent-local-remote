# Setup Kit for Linux

The kit is one folder for both systems. `alr kit <folder>` makes it. `kit/setup.sh` is the source of the
Linux script.

```
<folder>/setup.ps1
<folder>/setup.sh
<folder>/windows-x64/
<folder>/linux-x64/alr-target
<folder>/linux-arm64/alr-target
```

On the Target, run `sh setup.sh` as the person whose account the commands must use. The script asks for root
rights with sudo or doas, and then for the Tools Password. It needs systemd and no internet.

| Option | Effect |
|---|---|
| `--port <number>` | The TCP port. The default is **47820** |
| `--user <name>` | Commands run as this local user. The default is the person who runs the script |
| `--new-password` | Choose a new Tools Password. Connected Controllers keep their access |
| `--remove` | Delete everything that the setup made. It has no other option |

A second run repairs or updates the installation. It keeps the Controllers, the Tools Password, the port, the user
and a newer installed version.

A newer Controller also updates the Target Tool at its next connection. See ADR 0004. The messages are in
`journalctl -u alr-target`.

## Setup through SSH

If the PC already has an SSH server, nobody must go there:

```
alr setup [<user>@]<host> [--ssh-port <number>] [--ssh-config <file>] [--port <number>] [--user <name>]
```

The command opens a terminal window on the Controller. It copies the Setup Kit with the program `ssh` of the
Controller and runs `setup.sh` there. The person types all passwords in this window, so the agent does not see
them. The agent gets only the result.

- `ssh` uses the keys and the settings of the person. With no key, it asks for the account password two times: for
  the copy and for the setup. Then sudo can ask for it, and the script asks for the new Tools Password.
- If `ssh` does not know the PC, the person must compare its key and accept it. `StrictHostKeyChecking` cannot turn
  this off. But the settings can select another PC, or a file that already has its key, and then `ssh` asks no
  question. So the window first shows the address, the port and the files with known keys that `ssh` uses.
  If they are not correct, press Ctrl+C and type no password. Use `--ssh-config` only with a file that you trust.
- `--port` and `--user` go to `setup.sh`. A login as `root` needs `--user`.
- The Target needs `tar`. The copy is in a private folder in `/tmp`, and the script deletes it at the end.
- The person has 9 minutes. After that, `alr` closes the window. A second run is safe.
- On a Controller with no window, the person runs `alr-broker setup` with the same arguments in a terminal.

After the setup, `alr` does not use SSH. `alr connect` asks for the Tools Password one time, and the SSH server can
be turned off.

## What it makes

| Path | Content |
|---|---|
| `/opt/alr/bin/alr-target` | The program |
| `/opt/alr/bin/setup.sh` | A copy of the script. `alr remove` uses it when the last Controller removes itself |
| `/var/lib/alr` | The key, the access list and the Tools Password check. Only root can read it |
| `/etc/systemd/system/alr-target.service` | The service, with the port and the user |
| Firewall rules for ufw or firewalld | The port, only from private networks and the networks of this PC |

If no supported firewall is active, the script adds no rule and tells this to the person.

The rules open the port for all private IPv4 networks (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16 and 169.254.0.0/16),
and not only for the networks that the PC has during the setup. The reason: ufw and firewalld have no word for "the
networks of this PC", as Windows has with `LocalSubnet`. Their rules have fixed addresses. If the PC gets an address in
another network later, for example from a new router or Wi-Fi, a narrow rule would block each Controller, and nobody
could repair it from the Controller. The Target Tool does the exact check: for each connection, it reads the networks
that the PC has at that time, and it closes a connection from outside before the login.

## Removal

`sh setup.sh --remove` stops the service and all Jobs. Then it deletes the files and the firewall rules in the table
above. `alr remove <target>` on a Controller removes the access of that Controller. If no other Controller has access,
the Target Tool starts the same script as the systemd unit `alr-remove`. Its messages are in
`journalctl -u alr-remove`. If firewalld does not run at that time, its rules stay, and the script tells this.

## User account of commands and files

The service runs as root, because `--root` must work with no change to sudo. All other commands run as the
user after `--account` in the service file. The login shell of the user loads the login files (for example `.profile`) for
each command. Changes to these files therefore need no restart. Settings that only an interactive shell loads, such
as most of `.bashrc`, do not apply.

Operations on files (`alr read`, `alr write`, `alr push` and the others) also run as this user, in the process
`alr-target files`. They load no login files. With `--root`, a second process of this kind runs as root.
[docs/adr/0005](adr/0005-operations-on-files-in-the-account-of-the-person.md) has the reasons.
