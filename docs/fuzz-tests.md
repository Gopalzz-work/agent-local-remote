# Fuzz tests

A fuzz test gives a program millions of damaged or hostile inputs. It stops at the first crash, memory error, undefined
behaviour, hang, or access without a key. The tests use libFuzzer from Clang, and the address and undefined-behaviour
sanitizers. They work only on Linux.

| Test | Input |
|---|---|
| `link` | Packets on both sides of a connection, and LZ4 data |
| `login` | The texts of a login with the Tools Password, on both sides |
| `tls` | The first bytes of a connection, with the real TLS |
| `target` | The full Target Tool: connections, logins, and the arguments and data of each operation |
| `broker` | The full Broker: requests of the local connection, and packets of a hostile Target |

`target` and `broker` replace TLS, the network and the start of programs with parts in `tests/fuzz`. The files are
real, but Landlock lets the test write only in its own folder `/dev/shm/alr-fuzz-*`. If the kernel has no Landlock
version 3 (Linux 6.2 or later), these two tests do not start.

## Short run

```
cmake --workflow --preset linux-fuzz
```

CI does the same. Each test first runs the saved inputs in `tests/fuzz/inputs`. Then it looks for new defects for 30
seconds.

## Longer run

Do this before a release, and after a change of a packet, a login message or an operation. 10 minutes for each test is
the minimum.

```
cmake --preset linux-fuzz -DALR_FUZZ_SECONDS=3600
cmake --build --preset linux-fuzz
ctest --preset linux-fuzz -R short -j 5
```

The inputs that reach new code stay in `build/linux-fuzz/tests/fuzz/found`. The next run in the same build folder
continues with them.

## After a defect

1. The input is in `build/linux-fuzz/tests/fuzz/<test>-crash-*`. In CI, it is in the artifact `fuzz-inputs`.
2. Start it again: `build/linux-fuzz/bin/fuzz_<test> <file>`. Make it smaller: add `-minimize_crash=1 -runs=100000`.
3. Copy it to `tests/fuzz/inputs/<test>/` with a name that tells the defect. Then correct the code. CI runs this input
   each time.

## New operation or packet

Add an example to `tests/fuzz/seeds.ts` and start `bun tests/fuzz/seeds.ts`. If a new source file of the Target Tool
starts a program or changes the installation, add its replacement to `tests/fuzz/target_system.c`. A fuzz test must
never contain the real one.

`tests/fuzz/files.c` replaces the process for the operations on files (`src/target/files.h`): they run in the fuzz test
itself. `tests/fuzz/holders.c` replaces the process that holds a command (`src/target/holder.h`). There, a command never becomes
a Job, and no Job starts.
