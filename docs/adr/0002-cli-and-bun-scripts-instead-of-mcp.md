# CLI and Bun Scripts instead of an MCP server

The AI agent uses the `alr` CLI, not MCP tools. It sends one short command, or one JavaScript Script that does many steps in one call. Bun runs the Script on the Controller, and the Script uses names that agents already know (`$`, `read`, `write`, `edit`, `glob`, `grep`).

## Considered Options

- **MCP server**: rejected. The person prefers a CLI, and each step would need its own tool call.
- **QuickJS-ng inside `alr`**: rejected. It needs no installation, but Bun has more features.
- **A script engine inside the Target Tool**: rejected, to keep the Target Tool small.

## Consequences

- Bun is a prerequisite on the Controller. A Target does not need Bun.
- A Script has the full rights of the person on the Controller too.
