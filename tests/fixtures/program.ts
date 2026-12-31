// A program for the tests of "alr run". The first argument selects what it does.
const [action, ...rest] = process.argv.slice(2);
if (action === "arguments") {
  console.log(JSON.stringify(rest));
} else if (action === "exit") {
  process.exit(Number(rest[0]));
} else if (action === "copy") {
  // Counts and hashes the input, so that a lost or changed byte is found.
  const hash = new Bun.CryptoHasher("sha256");
  let size = 0;
  for await (const part of Bun.stdin.stream()) {
    hash.update(part);
    size += part.length;
  }
  console.log(`${size} ${hash.digest("hex")}`);
} else if (action === "lines") {
  // Writes numbered lines of 64 bytes, so that a missing part is visible.
  const count = Number(rest[0]);
  const writer = Bun.stdout.writer();
  for (let i = 0; i < count; i++) {
    writer.write(String(i).padStart(63, "0") + "\n");
    if (i % 10_000 === 0) await writer.flush();
  }
  await writer.end();
} else if (action === "tree") {
  // Starts a child that starts one more child. Each one writes its number and then waits.
  const depth = Number(rest[0]);
  console.log(process.pid);
  if (depth > 0) {
    Bun.spawn([process.execPath, import.meta.path, "tree", String(depth - 1)], {
      stdin: "ignore", stdout: "inherit", stderr: "inherit", detached: depth === 1,
    });
  }
  setInterval(() => {}, 1000);
}
