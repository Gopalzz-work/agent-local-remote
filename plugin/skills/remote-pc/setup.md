# Set up a Target

The person does each setup one time and chooses the Tools Password there. You prepare it, and the person types all passwords in a window or at the Target.

## Linux PC with an SSH server

1. Tell the person that a window opens and asks for the SSH password, the sudo password and a new Tools Password (12 characters or more).
2. Run `alr setup <user>@<host>` with a tool time limit of 10 minutes. `alr setup` with no arguments shows the options. For a login as root, add `--user <name>`: commands run in that account.
3. Tell the person to compare the address and the files with known keys that the window shows first. Use `--ssh-config` only with a file that the person named, because it can select another PC.
4. Continue with "Connect". It needs the IP address, which the window shows.

## Windows PC, or Linux PC with no SSH

1. `alr kit <folder>` makes the Setup Kit, for example on a USB drive or a shared folder.
2. Give the person the commands that `alr kit` prints. The person runs one of them at the Target, as administrator, and tells you the IP address that the setup shows.
3. Continue with "Connect".

## Connect

1. Run `alr connect <IP address>` with a tool time limit of 6 minutes. Tell the person to type the Tools Password in the window.
2. `alr name <IP address> <name>` gives the Target a name. Ask the person which one.
3. `alr ping <name>` and `alr info <name>` prove that it works.

## Problems

- **A different PC answers at a known address**: no command went to it. Tell the person. The address can belong to another PC now, or the PC has a new installation, or it is a false Target. Use `alr connect <address>` only after the person says that the different PC is correct.
- **A known Target has a new IP address**: use the new address one time. alr recognizes the Target, and its name works again.
- **After 5 wrong passwords**, the Target refuses new Controllers for 1 minute, and longer each time, up to 1 day. Each PC in the local network can cause this and keep the delay active. Controllers that already have access are not affected. A new Tools Password ends the delay. The person sets it at the Target (run the setup again with `-NewPassword`, on Linux `--new-password`), or asks you for `alr password` on a PC that has access.
- **No answer**: the PC is off, in another network, or the Target Tool is not installed. A Target accepts only addresses of its own networks. A VPN of the Target counts as one of them, so each PC in that VPN can try to log in.
- **The Target Tool starts a new version** or the connection stops for some seconds: a newer Controller updates it. Updates have no signature: the Target trusts each Controller that has access. Try again. The Jobs continue. The error says if the operation did not start. An update waits for commands and for changes of files. New ones can wait up to 10 s, and after 10 minutes the update stops and comes with a later connection.
