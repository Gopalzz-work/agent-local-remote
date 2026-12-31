// The errors that a Script gets, and the place in the Script where they started.

/** An error of alr, for example a missing file or a lost connection. */
export class AlrError extends Error {
  override name = "AlrError";
  constructor(message: string, readonly status = 1) {
    super(message);
  }
}

const sites = new WeakMap<Error, string>();

/**
 * Runs the work of one function of the library. An error in later asynchronous work has no line of the Script in
 * its own stack, so the stack of the call is kept for it.
 */
export async function traced<T>(site: string, work: () => Promise<T>): Promise<T> {
  try {
    return await work();
  } catch (error) {
    if (error instanceof Error && !sites.has(error)) sites.set(error, site);
    throw error;
  }
}

export const callSite = () => new Error().stack ?? "";
export const siteOf = (error: Error) => sites.get(error) ?? "";

/** An unknown name is an error, so that an option never gets lost. */
export function checkOptions(name: string, options: object, known: readonly string[]) {
  for (const key of Object.keys(options)) {
    if (!known.includes(key)) {
      throw new TypeError(name + " has no option \"" + key + "\". Its options are: " + known.join(", ") + ".");
    }
  }
}
