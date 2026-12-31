// Where the files of alr are.
import { join, resolve } from "node:path";

let folder = "";
let version = "";

/** The version of alr. */
export const setRelease = (text: string) => void (version = text);
export const release = () => version;

/** The same rule as in src/common/release.c: a text that is not a version is never newer or older. */
export function isNewer(one: string, other: string) {
  const pattern = /^(\d{1,6})\.(\d{1,6})\.(\d{1,6})$/;
  const [left, right] = [one, other].map((text) => pattern.exec(text)?.slice(1).map(Number));
  if (!left || !right) return false;
  const i = left.findIndex((number, at) => number !== right[at]);
  return i >= 0 && (left[i] ?? 0) > (right[i] ?? 0);
}

export const setStateFolder = (path: string) => void (folder = path);
export function stateFolder() {
  if (!folder) throw new Error("The state folder is not known.");
  return folder;
}

/** This folder is beside the program alr. */
export const alrProgram = resolve(import.meta.dir, "..", process.platform === "win32" ? "alr.exe" : "alr");
export const endpointFile = () => join(stateFolder(), "broker.endpoint");
