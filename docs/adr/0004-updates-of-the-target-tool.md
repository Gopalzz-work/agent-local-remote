# The old Target Tool starts the new one

A newer Broker sends the program for the system of the Target, and the old Target Tool puts it in place. The old process then stays as the parent of the new one until the service or the PC restarts. It starts the new program, checks that it answers with the correct key, and brings the old file back if it does not. The service manager sees no change, so the same code works for the Windows service, for systemd and for a Target Tool that a person starts.

## Considered Options

- **A separate updater that restarts the service**: rejected. It needs different code for each service manager, and only a real installation can test it.
- **Let the service manager start the new file**: rejected. Nothing then brings the old file back if the new version does not start.

## Consequences

- After an update, two processes run until the next restart of the service. A later update does not add a third one.
- An older version starts a newer one. So these parts can never change: the packets of the operation UPDATE, `alr-target --version`, the options of `alr-target run`, its first line of output, the exit code 75 and the name of the new file.
- The Controller needs the Target Tool for Windows x64, Linux x64 and Linux ARM64 in the folder `kit` beside `alr-broker`. Without the correct one, the old version continues.
- An update waits for commands and for operations that change data, and for no other one. A client that waits for a Job or follows its output gets a clear error, and it can try again. When the new version is ready, new commands and changes wait for 10 seconds at most, so that short commands that overlap cannot delay the update without end. If a longer command runs, new ones start again for 1 minute, and then the Target Tool tries the same again. After 10 minutes the update ends with an error in the log of the Broker, and the next connection tries it again.
- If the power fails while the new version starts for the first time, the next start uses the new version with no check.
