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

## What it makes

| Path | Content |
|---|---|
| `/opt/alr/bin/alr-target` | The program |
| `/opt/alr/bin/setup.sh` | A copy of the script. `alr remove` uses it when the last Controller removes itself |
| `/var/lib/alr` | The key, the access list and the Tools Password check. Only root can read it |
| `/etc/systemd/system/alr-target.service` | The service, with the port and the user |
| Firewall rules for ufw or firewalld | The port, only from private networks and the networks of this PC |

If no supported firewall is active, the script adds no rule and tells this to the person.

## Removal

`sh setup.sh --remove` stops the service and all Jobs. Then it deletes the files and the firewall rules in the table
above. `alr remove <target>` on a Controller removes the access of that Controller. If no other Controller has access,
the Target Tool starts the same script as the systemd unit `alr-remove`. Its messages are in
`journalctl -u alr-remove`. If firewalld does not run at that time, its rules stay, and the script tells this.

## User account of commands

The service runs as root, because `alr run --root` must work with no change to sudo. All other commands run as the
user after `--account` in the service file. The login shell of the user loads the login files (for example `.profile`) for
each command. Changes to these files therefore need no restart. Settings that only an interactive shell loads, such
as most of `.bashrc`, do not apply.
