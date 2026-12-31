# The account of file operations

Commands run in the account of the person. File operations do not: `read`, `write`, `edit`, `push`, `delete` and the other ones run as root on Linux and as the system on Windows.

- A new file or folder belongs to root or the system, so the person can possibly not change it. After you make files in a home folder on Linux, correct the owner: `alr run <target> --root 'chown -R <user>: <new folder>'`.
- File operations follow links in the path. In a folder that a program with fewer rights can change, a link can lead to a system file. There, use commands (`alr run`), because they have only the rights of the person.
- Network drives of the person are not visible. Use commands for them.
