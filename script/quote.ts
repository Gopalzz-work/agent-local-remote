// Puts the values of a template into the text of a command, so that each value stays one text and is never code.
//
// The place of the value decides how it must be written: in a word, in "..." or in '...'. So a small scanner
// follows the quotes of the command. It does not know the full language. If it cannot be sure, it throws an
// error, and never guesses.

export type Simple = string | number | bigint | boolean;
export type Value = Simple | readonly Simple[] | { readonly raw: string };
export type ShellKind = "powershell" | "posix" | "cmd";

type Context = "code" | "double" | "single" | "ansi" | "brace" | "comment" | "block" | "here";

const advice = " Use an environment variable with .env(), or exec(program, [arguments]), which needs no quotes.";
const refuse = (reason: string): never => {
  throw new TypeError(reason + advice);
};

/** undefined: nobody knows the rules of this shell. */
export function shellKind(shell: string): ShellKind | undefined {
  const name = shell.replace(/^.*[\\/]/, "").toLowerCase().replace(/\.exe$/, "");
  if (name === "powershell" || name === "pwsh") return "powershell";
  if (name === "cmd") return "cmd";
  return ["sh", "bash", "dash", "ash", "zsh", "ksh"].includes(name) ? "posix" : undefined;
}

/** A template keeps each backslash, so that Windows paths are easy. Only \` and \${ lose it. */
const literal = (raw: string) => raw.replace(/\\(`|\$\{)/g, "$1");

function text(value: unknown): string {
  if (typeof value === "string") {
    if (value.includes("\0")) refuse("A value in a command cannot contain a null character.");
    return value;
  }
  if (typeof value === "number" || typeof value === "bigint" || typeof value === "boolean") return String(value);
  throw new TypeError("A value in a command must be a string, a number, a boolean, an array of them, or { raw: text }. "
    + "It is " + (value === null ? "null" : typeof value) + ".");
}

const isRaw = (value: unknown): value is { raw: string } =>
  typeof value === "object" && value !== null && "raw" in value && typeof value.raw === "string";

/** The part that is the same for each shell: a stack of places. */
abstract class Scanner {
  out = "";
  protected stack: Context[] = ["code"];
  /** From here on, the place of a value is not sure. */
  protected unsure = "";
  /** The next character has a special meaning because of the last one. */
  protected open = "";

  protected get context(): Context {
    return this.stack.at(-1) ?? "code";
  }

  feed(part: string) {
    if (part === "") return;
    if (this.open) this.unsure = this.open;
    for (let i = 0; i < part.length;) {
      const size = this.step(part, i);
      this.out += part.slice(i, i + size);
      i += size;
      this.after();
    }
    this.open = this.openAt(part);
  }

  /** Reads one element at <i> and returns its size. */
  protected abstract step(part: string, i: number): number;
  protected abstract openAt(part: string): string;
  protected after() {}

  protected check() {
    if (this.unsure) refuse("A value cannot come after " + this.unsure + ".");
    if (this.open) refuse("A value cannot come directly after " + this.open + ".");
    if (this.context === "comment" || this.context === "block") refuse("A value cannot be in a comment.");
    if (this.context === "here") refuse("A value cannot be in a here-string. Use write() for a file.");
    if (this.context === "brace" || this.context === "ansi") refuse("A value cannot be in ${...} or $'...'.");
  }
}

class PosixScanner extends Scanner {
  #wordStart = true;

  protected step(part: string, i: number): number {
    const at = part.charAt(i);
    const next = part.charAt(i + 1);
    const wordStart = this.#wordStart;
    this.#wordStart = false;
    switch (this.context) {
      case "single":
        if (at === "'") this.stack.pop();
        return 1;
      case "ansi":
        if (at === "'") this.stack.pop();
        return at === "\\" ? 2 : 1;
      case "comment":
        if (at === "\n") {
          this.stack.pop();
          this.#wordStart = true;
        }
        return 1;
      case "brace":
        if (at === "}") this.stack.pop();
        else if (/['"\\`$({]/.test(at)) this.unsure = "${...} with quotes or another $ in it";
        return 1;
      default:
    }
    if (at === "\\") return 2;
    if (at === "`") this.unsure = "a backquote. Use $(...)";
    if (at === "$" && next === "(") {
      this.stack.push("code");
      this.#wordStart = true;
      return 2;
    }
    if (at === "$" && next === "{") {
      this.stack.push("brace");
      return 2;
    }
    if (this.context === "double") {
      if (at === '"') this.stack.pop();
      return 1;
    }
    if (at === "$" && next === "'") {
      this.stack.push("ansi");
      return 2;
    }
    if (at === "'") this.stack.push("single");
    if (at === '"') this.stack.push("double");
    if (at === "(") this.stack.push("code");
    if (at === ")" && this.stack.length > 1) this.stack.pop();
    if (at === "#" && wordStart) this.stack.push("comment");
    if (part.startsWith("<<<", i)) return 3;
    if (at === "<" && next === "<") this.unsure = "<<. Use write() for a file, or .stdin()";
    if (wordStart && this.stack.length > 1 && /^case\s/.test(part.slice(i))) this.unsure = "case in $(...)";
    this.#wordStart = /[\s;|&()]/.test(at);
    return 1;
  }

  protected openAt(part: string) {
    if (this.context !== "code" && this.context !== "double") return "";
    if (/(^|[^\\])(\\\\)*\\$/.test(part)) return "a backslash";
    return /(^|[^\\])(\\\\)*\$$/.test(part) ? "$" : "";
  }

  value(value: unknown) {
    this.check();
    this.#wordStart = false;
    if (this.context === "code") {
      const quoted = (one: unknown) => "'" + text(one).replaceAll("'", "'\\''") + "'";
      this.out += Array.isArray(value) ? value.map(quoted).join(" ") : quoted(value);
      return;
    }
    if (Array.isArray(value)) refuse("An array cannot be in quotes.");
    this.out += this.context === "double"
      ? text(value).replace(/[\\"$`]/g, "\\$&")
      : text(value).replaceAll("'", "'\\''");
  }
}

// PowerShell also reads the typographic quotes as quotes.
const singles = /['\u2018-\u201b]/;
const doubles = /["\u201c-\u201e]/;
const powershellSingle = (value: string) => "'" + value.replace(/['\u2018-\u201b]/g, "$&$&") + "'";
const powershellDouble = (value: string) => value.replace(/[`$"\u201c-\u201e]/g, "`$&");

/**
 * Windows PowerShell does not protect a quote in an argument for a program, and cmd reads the arguments of a
 * batch file as code. A cmdlet needs the value with no change. So the Target decides it when the command runs.
 */
const helper = [
  "function alr_argument($c,$v){$k=Get-Command $c -ErrorAction 0|Select-Object -First 1",
  "if($k.CommandType -eq 'Alias'){$k=$k.ResolvedCommand}",
  "if($k.CommandType -ne 'Application'){return $v}",
  "if($k.Source -match '\\.(bat|cmd)$'){if($v -match '[\"&|<>^%\\r\\n]'){"
    + "throw 'A value with one of the characters \" & | < > ^ % cannot go to a batch file safely.'};return $v}",
  "if($PSVersionTable.PSVersion -ge [version]'7.3' -and $PSNativeCommandArgumentPassing -ne 'Legacy'){return $v}",
  "if($v -eq ''){return '\"\"'}",
  // Windows PowerShell adds quotes only if a space has an even number of quotes before it.
  "if($v -match '\\s'){$s=$v.Split([char]34);$n=$false;for($i=0;$i -lt $s.Length;$i+=2){if($s[$i] -match '\\s'){$n=$true}}",
  "if(-not $n){throw 'Windows PowerShell cannot give this value to a program, because each space is in double quotes. "
    + "Use exec(program, [arguments]) in the Script.'}}",
  "$v=$v -replace '(\\\\*)\"','$1$1\\\"'",
  "if($v -match '\\s'){$v=$v -replace '(\\\\+)$','$1$1'}",
  "$v};",
].join(";");

type Statement = { from: number; after: string };

class PowerShellScanner extends Scanner {
  needsHelper = false;
  /** The start of the current statement in <out>, and the character before it. */
  #statement: Statement = { from: 0, after: "" };
  readonly #statements: Statement[] = [];
  /** A word can start here at the earliest. */
  #bareFrom = 0;
  #boundary = "";
  #bareEnds = false;

  protected override after() {
    if (this.#boundary) this.#statement = { from: this.out.length, after: this.#boundary };
    if (this.#boundary || this.#bareEnds) this.#bareFrom = this.out.length;
    this.#boundary = "";
    this.#bareEnds = false;
  }

  #enter() {
    this.#statements.push(this.#statement);
    this.stack.push("code");
    this.#boundary = "(";
  }

  #leave() {
    this.stack.pop();
    this.#bareEnds = true;
  }

  protected step(part: string, i: number): number {
    const at = part.charAt(i);
    const next = part.charAt(i + 1);
    switch (this.context) {
      case "single":
        if (singles.test(at)) this.#leave();
        return 1;
      case "comment":
        if (at === "\n") {
          this.stack.pop();
          this.#boundary = "\n";
        }
        return 1;
      case "block":
        if (at !== "#" || next !== ">") return 1;
        this.#leave();
        return 2;
      case "here":
        if (at !== "\n" || !/^['"\u2018-\u201e]@/.test(part.slice(i + 1, i + 3))) return 1;
        this.#leave();
        return 3;
      case "brace":
        if (at === "}") this.#leave();
        if (at === "`") this.unsure = "${...} with a backquote in it";
        return 1;
      default:
    }
    if (at === "`") {
      this.#bareEnds = true;
      return 2;
    }
    if (at === "$" && next === "(") {
      this.#enter();
      return 2;
    }
    if (at === "$" && next === "{") {
      this.stack.push("brace");
      return 2;
    }
    if (this.context === "double") {
      if (doubles.test(at)) this.#leave();
      return 1;
    }
    if (at === "@" && (singles.test(next) || doubles.test(next))) {
      this.stack.push("here");
      return 2;
    }
    if (singles.test(at)) this.stack.push("single");
    if (doubles.test(at)) this.stack.push("double");
    if (at === "(") this.#enter();
    if (at === ")" && this.stack.length > 1) {
      this.#leave();
      this.#statement = this.#statements.pop() ?? this.#statement;
    }
    if (at === "<" && next === "#") {
      this.stack.push("block");
      return 2;
    }
    if (at === "#" && /(^|[\s;|&(){},])$/.test(this.out)) this.stack.push("comment");
    if (part.startsWith("--%", i)) this.unsure = "--%";
    if (part.startsWith("&&", i)) {
      this.#boundary = "|";
      return 2;
    }
    if (/[;|\n{}]/.test(at)) this.#boundary = at;
    return 1;
  }

  protected openAt(part: string) {
    if (this.context !== "code" && this.context !== "double") return "";
    if (/(^|[^`])(``)*`$/.test(part)) return "a backquote";
    if (part.endsWith("$")) return "$";
    return this.context === "code" && /(^|[\s;|&(){},])@$/.test(part) ? "@" : "";
  }

  /** The program of the current statement, as an expression. undefined: the statement is not a command. */
  #command() {
    const segment = this.out.slice(this.#statement.from)
      .replace(/^\s*(\[[\w.]+\])?\$[\w:]+\s*=\s*/, "").trimStart();
    const called = /^&\s*(\$[\w:]+|'(?:[^']|'')*'|"[^"$`]*")\s/.exec(segment)?.[1];
    if (called) return called;
    const name = /^(?:&\s*)?([\w.\-/\\:~+]+)\s/.exec(segment)?.[1];
    if (!name && segment.startsWith("&")) refuse("The program of this command is not clear.");
    return name ? powershellSingle(name) : undefined;
  }

  /** An argument that Windows PowerShell can change on its way to a program. */
  #argument(value: string, expression: string) {
    if (value !== "" && !/["&|<>^%\r\n]/.test(value) && !(/\s/.test(value) && value.endsWith("\\"))) return expression;
    const command = this.#command();
    if (!command) return expression;
    this.needsHelper = true;
    return "(alr_argument " + command + " " + expression + ")";
  }

  /**
   * Writes the value <values[i]> and the characters around it that belong to the same word, for example
   * ${folder}\file.txt. PowerShell would divide 'a b'\file.txt into two arguments, so the word gets one pair of
   * quotes. Returns the number of values that were used. literals[i] is the text before values[i].
   */
  value(values: readonly unknown[], literals: string[], i: number): number {
    this.check();
    const value = values[i];
    if (this.context !== "code") {
      if (Array.isArray(value)) refuse("An array cannot be in quotes.");
      this.out += this.context === "double"
        ? powershellDouble(text(value))
        : text(value).replace(/['\u2018-\u201b]/g, "$&$&");
      return 1;
    }
    const before = this.#wordBefore();
    const start = this.out.slice(0, this.out.length - before.length);
    if (start.length === this.#bareFrom && this.#statement.from !== this.#bareFrom && /['"\u2018-\u201e)}]$/.test(start)) {
      refuse("A value directly after a quote or a bracket is not clear. Put the full word in double quotes.");
    }
    if (Array.isArray(value)) {
      if (before || /^[^\s;|&(){},]/.test(literals[i + 1] ?? "")) refuse("An array must be a word of its own.");
      const items = value.map((one) => this.#argument(text(one), powershellSingle(text(one))));
      // A program gets a list with only commas as one argument, but the items of @(...) as many.
      this.out += "@(" + items.join(",") + ")";
      this.#bareFrom = this.out.length;
      return 1;
    }
    let word = before;
    let plain = before;
    let used = 0;
    for (let more = true; more;) {
      const one = text(values[i + used]);
      used++;
      const rest = literals[i + used] ?? "";
      const after = this.#wordAfter(rest, before);
      literals[i + used] = rest.slice(after.length);
      word += powershellDouble(one) + after;
      plain += one + after;
      const next = values[i + used];
      more = after.length === rest.length && i + used < values.length && !Array.isArray(next) && !isRaw(next);
      if (more && after.endsWith("$")) refuse("A value cannot come directly after $.");
    }
    if (/^['"`(\u2018-\u201e]/.test(literals[i + used] ?? "")) {
      refuse("A value directly before a quote or a bracket is not clear. Put the full word in double quotes.");
    }
    const alone = used === 1 && plain === text(value);
    const isNumber = alone && typeof value === "number" && /^\d+$/.test(plain);
    const quoted = isNumber ? plain : alone ? powershellSingle(plain) : '"' + word + '"';
    // PowerShell reads a text at the start of a statement as a value. With & it is the program, as in other shells.
    const isProgram = ["", ";", "|", "\n"].includes(this.#statement.after) && !isNumber
      && start.slice(this.#statement.from).trim() === "" && !/^\s*\|/.test(literals[i + used] ?? "");
    this.out = start + (isProgram ? "& " + quoted : this.#argument(plain, quoted));
    this.#bareFrom = this.out.length;
    return used;
  }

  #wordBefore() {
    let word = /[\p{L}\w\-./\\:*?%+~@#$=]*$/u.exec(this.out.slice(this.#bareFrom))?.[0] ?? "";
    if (!word.startsWith("-")) word = word.slice(word.lastIndexOf("=") + 1);
    // -Name:value of a cmdlet, and the range 1..5.
    return /^-[\w-]+:$/.test(word) || /^\d+\.\.$/.test(word) ? "" : word;
  }

  #wordAfter(rest: string, before: string) {
    if (/^\.\.(\d|\$|$)/.test(rest)) return "";
    const characters = before.startsWith("-") ? /^[\p{L}\w\-./\\:*?%+~@#$=]*/u : /^[\p{L}\w\-./\\:*?%+~@#$]*/u;
    return characters.exec(rest)?.[0] ?? "";
  }
}

function cmdValue(value: unknown): string {
  if (Array.isArray(value)) return value.map(cmdValue).join(" ");
  const plain = text(value);
  if (!/^[\p{L}\w \-./\\:,=@+~]*$/u.test(plain) || plain.endsWith("\\")) {
    refuse("No quotes are safe for this value in cmd: " + JSON.stringify(plain) + ".");
  }
  return '"' + plain + '"';
}

export function compose(raw: readonly string[], values: readonly unknown[], kind: ShellKind): string {
  // JavaScript needs C:\folder\\${name}, because \${ is not the start of a value. The second backslash is not
  // necessary for the command. But \\${computer}\share is the start of a network path.
  const literals = raw.map((part, i) => literal(
    kind !== "posix" && i < values.length ? part.replace(/([^\s\\"'])((?:\\\\)+)$/, (_, before: string, slashes: string) =>
      before + slashes.slice(slashes.length / 2)) : part));
  if (kind === "cmd") {
    return literals.map((part, i) => {
      if (i >= values.length) return part;
      const value = values[i];
      return part + (isRaw(value) ? value.raw : cmdValue(value));
    }).join("");
  }
  const scanner = kind === "posix" ? new PosixScanner() : new PowerShellScanner();
  scanner.feed(literals[0] ?? "");
  for (let i = 0; i < values.length;) {
    const value = values[i];
    if (isRaw(value)) {
      scanner.feed(value.raw);
      i++;
    } else if (scanner instanceof PowerShellScanner) {
      i += scanner.value(values, literals, i);
    } else {
      scanner.value(value);
      i++;
    }
    scanner.feed(literals[i] ?? "");
  }
  return (scanner instanceof PowerShellScanner && scanner.needsHelper ? helper : "") + scanner.out;
}
