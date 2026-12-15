// The tinyscript tool's outer layer, in TypeScript (apps/AGENTS.md). The C shell (apps/cli/shell.c)
// runs it in a Tinyscript session for what the tool says about itself: its help and a command's,
// its version, a shell's completion script, and the nearest command to a word that names none. It
// talks to the shell only through the host protocol:
//
//   request("cli.table", [])        spec/cli.xml's tables as build/cli.inc holds them: the help,
//                                   the version, each command's name, hidden and help, and each
//                                   shell's completion script as its lines
//   notify("stdout.write", [text])  text to standard output, as it is
//   notify("stderr.write", [text])  text to standard error, as it is
//
// main(args) takes the action and its operands, and returns the exit status:
//
//   ["help"]                     the tool's help
//   ["help", NAME]               NAME's help, or that no command is NAME, with the nearest
//   ["version"]                  the version
//   ["completions", SHELL]       SHELL's completion script, or which shells there are
//   ["unknown", WORD]            that WORD is no command or file, with the nearest command
import { notify, request } from "tinyscript:host";

interface Command {
  name: string;
  hidden: boolean;
  help: string;
}

interface Completion {
  shell: string;
  lines: Array<string>; // The script's lines, each with its newline.
}

interface Table {
  help: string;
  version: string;
  commands: Array<Command>;
  completions: Array<Completion>;
}

const SUCCEEDED = 0;
const FAILED = 1;

function print(text: string): number {
  notify("stdout.write", [text]);
  return SUCCEEDED;
}

function complain(text: string): number {
  notify("stderr.write", ["tinyscript: " + text + "\n"]);
  return FAILED;
}

// The Levenshtein distance between two names, one row at a time.
function editDistance(left: string, right: string): number {
  const row: Array<number> = [];
  for (let column = 0; column <= right.length; column++) row.push(column);
  for (let line = 1; line <= left.length; line++) {
    let diagonal = row[0];
    row[0] = line;
    for (let column = 1; column <= right.length; column++) {
      const above = row[column];
      const replaced = diagonal + (left[line - 1] === right[column - 1] ? 0 : 1);
      const inserted = Math.min(above, row[column - 1]) + 1;
      row[column] = Math.min(replaced, inserted);
      diagonal = above;
    }
  }
  return row[right.length];
}

// " (did you mean NAME?)" for the visible command nearest to word, when it is close enough to be a
// slip: at most two edits, and fewer than the word has letters; the first of the nearest wins.
function suggestion(table: Table, word: string): string {
  let best = "";
  let nearest = 3;
  for (const command of table.commands) {
    if (command.hidden) continue;
    const distance = editDistance(word, command.name);
    if (distance < nearest && distance < word.length) {
      best = command.name;
      nearest = distance;
    }
  }
  return best === "" ? "" : " (did you mean " + best + "?)";
}

// The tool's help, or a command's: hidden commands too, whose help says what replaced them.
function help(table: Table, operands: Array<string>): number {
  if (operands.length === 0) return print(table.help);
  const name = operands[0];
  for (const command of table.commands) {
    if (command.name === name) return print(command.help);
  }
  return complain("no command " + name + suggestion(table, name));
}

// "a, b or c" of the shells the table has scripts for.
function shells(table: Table): string {
  let list = "";
  for (let index = 0; index < table.completions.length; index++) {
    const separator = index === 0 ? "" : index === table.completions.length - 1 ? " or " : ", ";
    list = list + separator + table.completions[index].shell;
  }
  return list;
}

function completions(table: Table, shell: string): number {
  for (const completion of table.completions) {
    if (completion.shell === shell) return print(completion.lines.join(""));
  }
  return complain("completions takes " + shells(table) + ", not " + shell);
}

export function main(args: Array<string>): number {
  const table = request("cli.table", []) as Table;
  const action = args.length === 0 ? "" : args[0];
  const operands = args.slice(1);
  if (action === "help") return help(table, operands);
  if (action === "version") return print(table.version);
  if (action === "completions" && operands.length === 1) return completions(table, operands[0]);
  if (action === "unknown" && operands.length === 1) {
    return complain("no command or file " + operands[0] + suggestion(table, operands[0]));
  }
  return complain("the TypeScript layer has no action " + action);
}
