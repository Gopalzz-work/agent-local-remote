// Where the files of alr are.
import { join, resolve } from "node:path";

let folder = "";

export const setStateFolder = (path: string) => void (folder = path);
export function stateFolder() {
  if (!folder) throw new Error("The state folder is not known.");
  return folder;
}

/** This folder is beside the program alr. */
export const alrProgram = resolve(import.meta.dir, "..", process.platform === "win32" ? "alr.exe" : "alr");
export const endpointFile = () => join(stateFolder(), "broker.endpoint");
