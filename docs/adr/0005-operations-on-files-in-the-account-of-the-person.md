# Operations on files in the account of the person

The Target Tool runs as root or as the system, and it gets paths from an agent. A program with no special rights can put a link into such a path, so the Target Tool could read or change each file of the Target. Therefore the Target Tool opens no path of a request. It starts `alr-target files`, the same program in the account of the person who did the setup, and that process does all operations on files: read, write, edit, list, find, search, move, delete and both sides of a copy. The system then checks the rights of the person each time that it opens a path, also when a link changes at that moment. `--root` uses a second process that runs as root, only on Linux.

## Considered Options

- **Check the links before the open**: rejected. A link can change after the check.
- **Change the rights of the Target Tool only during each operation** (`setresuid` and `setgroups` on Linux, impersonation on Windows): rejected. The thread keeps the possibility to go back to root or the system. A file system of the person, for example FUSE or a network drive, could stop the event loop of the service. On Windows, a system library that loads during the impersonation could see the drive letters of the person.
- **`setfsuid` only**: rejected. It keeps the supplementary groups of root.
- **One process for each operation**: rejected. Windows needs about 35 ms for the start of a process, and a Script does many small operations.

## Consequences

- The process starts with the first operation, serves all Controllers, and ends after 30 seconds without work. So new groups or a new login of the person count after that time.
- On Linux it has the user, the group and the supplementary groups of the person, no capability, and only its three streams. No login file runs, so the `umask` of a login file does not count.
- On Windows it has the token that commands have, without the privileges that pass the access rights of files (backup, restore, take ownership and others). The owner of a new file is the person. With administrator rights it is the group of the administrators, as for each elevated program: an owner can always change the access list, so the programs of the person without these rights could else change such a file. An old file keeps its owner if Windows permits it. If not, the new file has the normal owner and the access list of the old one. If the person is an administrator, the process has administrator rights, as commands have. So a link still leads to each file that an administrator can change.
- The process of the person is not trusted, because other programs of the person can change it. The Target Tool checks its packets as packets from the network.
- If the account cannot be used, the operation fails with the error that a command gives. It never runs as root or as the system instead.
- If a canceled operation does not stop in 30 seconds, for example because of a network drive, the Target Tool stops the process. The other operations of that account at the same time then fail with a clear error.
- All Controllers share this process, so an operation that hangs also stops the operations of the other Controllers until then. One process for each Controller would prevent it. We do not have it, because the limits for the full Target (copies, folder visits) are in this process, and each process also needs places in the lists of processes and streams of the Target Tool.
- A process that is not necessary any more gets 5 seconds to end. Then the Target Tool stops it, because another program of the person can prevent its end. At most 4 old processes of one account can wait for their end. With more, operations on files fail until one ends.
- If the process ends by force, the system deletes the file of a copy that is not complete. On Linux the file has no name until all data is there (`O_TMPFILE`), and on Windows it is marked for deletion. NFS, FAT and some other volumes on Linux cannot do this: a file with the name `.alr-*.tmp` then stays. It also stays if the end comes in the short moment between the last byte and the change of the name. The Target Tool does not delete such files, because it must not open a path of the person.
- The state files, the updates and the output of the Jobs stay with the Target Tool. Their folders permit no change by the person, so a person cannot put a link there.
- The data of a copy goes through one more process.
