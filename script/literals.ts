// Finds texts that each match of a regular expression must contain. The Target can search only for a plain text,
// so it finds the possible lines, and the Script then applies the full expression to them.

/** undefined: no text is certain, so all lines are possible. Else each match contains one of these texts. */
export type Literals = string[] | undefined;

const MAX_LITERALS = 16;
const MAX_LENGTH = 200;
class Unknown extends Error {}

/** Every line that matches has one of the results. It is correct to find too little, but never a wrong text. */
export function literalsOf(expression: RegExp): Literals {
  // With these flags, more characters are equal than A to Z, or a class can have other classes in it.
  if (expression.flags.includes("v") || (expression.ignoreCase && expression.unicode)) return undefined;
  const source = expression.source;
  let at = 0;

  const shortest = (texts: string[]) => Math.min(...texts.map((text) => text.length));
  const better = (one: Literals, two: Literals) => (!one || (two && shortest(two) > shortest(one)) ? two : one);

  /** Reads a quantifier. "none": exactly one time. "more": one time or more. "maybe": possibly zero times. */
  function quantifier(): "none" | "more" | "maybe" {
    const match = /^(?:[*+?]|\{\d+(?:,\d*)?\})\??/.exec(source.slice(at));
    if (!match) return "none";
    at += match[0].length;
    return match[0].startsWith("+") ? "more" : "maybe";
  }

  function skipClass() {
    for (at++; source[at] !== "]"; at++) {
      if (at >= source.length) throw new Unknown();
      if (source[at] === "\\") at++;
    }
    at++;
  }

  function group(): Literals {
    const start = /^\((\?(?:[:=!]|<[=!]|<[^>]*>|.))?/.exec(source.slice(at))?.[0] ?? "(";
    at += start.length;
    const inside = choices();
    if (source[at] !== ")") throw new Unknown();
    at++;
    const times = quantifier();
    if (/^\(\?(?:[=!]|<[=!])$/.test(start) || times === "maybe") return undefined;
    if (start !== "(" && start !== "(?:" && !start.startsWith("(?<")) throw new Unknown();
    return inside;
  }

  function sequence(): Literals {
    let best: Literals;
    let run = "";
    const finish = () => {
      if (run) best = better(best, [run]);
      run = "";
    };
    while (at < source.length && source[at] !== "|" && source[at] !== ")") {
      let character = source.charAt(at);
      if (character === "(") {
        finish();
        best = better(best, group());
        continue;
      }
      if (character === "[") {
        finish();
        skipClass();
        quantifier();
        continue;
      }
      if (character === "\\") {
        at++;
        character = source.charAt(at);
        if (/[bBdDwWsS]/.test(character)) {
          finish();
          at++;
          quantifier();
          continue;
        }
        if (character === "" || /[A-Za-z0-9]/.test(character)) throw new Unknown();
      } else if (/[.^$]/.test(character)) {
        finish();
        at++;
        quantifier();
        continue;
      }
      if (character === "\n" || character === "\r") throw new Unknown();
      const code = source.codePointAt(at) ?? 0;
      const full = String.fromCodePoint(code);
      at += full.length;
      const times = quantifier();
      if (times !== "maybe") run += full;
      if (times !== "none") finish();
    }
    finish();
    return best;
  }

  function choices(): Literals {
    let all: Literals = [];
    for (;;) {
      const one = sequence();
      all = one && all ? [...all, ...one] : undefined;
      if (source[at] !== "|") return all;
      at++;
    }
  }

  try {
    const found = choices();
    if (at < source.length || !found || found.length > MAX_LITERALS) return undefined;
    if (expression.ignoreCase && found.some((text) => /[^\x00-\x7f]/.test(text))) return undefined;
    return [...new Set(found.map((text) => Array.from(text).slice(0, MAX_LENGTH).join("")))];
  } catch (error) {
    if (error instanceof Unknown) return undefined;
    throw error;
  }
}

/** A text is an expression in the style of ripgrep, as for Grep of Claude Code. */
export function toExpression(pattern: string | RegExp, ignoreCase: boolean): RegExp {
  if (pattern instanceof RegExp) {
    const flags = pattern.flags.replace(/[gyd]/g, "");
    return new RegExp(pattern.source, ignoreCase && !flags.includes("i") ? flags + "i" : flags);
  }
  if (pattern === "") throw new TypeError("grep needs a pattern.");
  if (/\[\[:\w+:\]/.test(pattern)) throw new TypeError("grep does not know classes such as [[:alpha:]]. Use [A-Za-z] or \\w.");
  const inline = /^\(\?i\)/.test(pattern);
  const source = inline ? pattern.slice(4) : pattern;
  try {
    return new RegExp(source, ignoreCase || inline ? "i" : "");
  } catch (error) {
    throw new TypeError("The pattern of grep is not a correct regular expression: " + (error instanceof Error ? error.message : ""));
  }
}
