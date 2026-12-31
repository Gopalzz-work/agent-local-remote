import { afterEach, expect, test } from "bun:test";
import { Rig } from "./rig";

let rig: Rig;
afterEach(() => rig.stop());

test("ping starts the Broker and prints the answer of the Target", async () => {
  rig = await Rig.start();
  expect(rig.brokerRuns).toBe(false);
  const result = await rig.alr("ping", rig.address);
  expect(result.err).toBe("");
  expect(result.out).toMatch(new RegExp(`^${rig.address} answered in \\d+ ms\\n$`));
  expect(result.code).toBe(0);
  expect(rig.brokerRuns).toBe(true);
});
