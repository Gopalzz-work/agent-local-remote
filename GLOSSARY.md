# Agent Local Remote

Lets an AI agent work on another PC on the same local area network as if it were the local PC.

## Language

**Controller**:
The PC where the person and the AI agent work.
_Avoid_: Host, client, local PC

**Target**:
A PC on the same local area network that the AI agent operates from the Controller.
_Avoid_: Remote, server, slave, node

**Target Tool**:
The program of this project that is installed on a Target.
_Avoid_: Agent, daemon, remote agent

**Broker**:
The background program on the Controller that keeps one open connection to each Target and shares it between commands.
_Avoid_: Daemon, proxy, server

**Job**:
A command on a Target that the AI agent starts as long work. It continues when the connection stops.
_Avoid_: Task, background process, session

**Script**:
A program that the AI agent writes to do many steps on one or more Targets in one call.
_Avoid_: Macro, batch, playbook

**Setup Kit**:
A folder that a person takes to a Target and runs there once, so that the Controller can connect to it.
_Avoid_: Installer, bootstrap, USB script

**Tools Password**:
The password of one Target that lets a new Controller connect to it. The first person who sets up the Target chooses it.
_Avoid_: Account password, PIN, passphrase
