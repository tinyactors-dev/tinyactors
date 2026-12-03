# ADR work packets

An ADR that needs more than a commit or two lists its work as packets in
`docs/adr/NNNN-packets.xml`: every surface it changes (by product), the
packets in phases (each with what it touches, how things work `now`, how
they work once it lands, written as if built (`then`), its steps, the
checks that say it is done, and what it waits for), the questions for the
maintainer, the candidates the ADR makes possible but does not decide,
and what is out of scope. [ADR 0022's](../0022-packets.xml) is the first.

This directory holds the file's structure, its rules and the queries
over it. They run on [sxml](https://github.com/tinyactors-dev/sxml),
pinned in the root `mise.toml`; the `packets:*` tasks run them
(`mise/tasks/packets/`, `mise/lib/packets.rb`). An `[adr]` argument is an
ADR number (`22`, `0022`) or a path; without one a task takes the newest
ADR's file, and a task given an `<id>` finds the file that has it.

| Task | What it prints or does | Runs |
|---|---|---|
| `mise run packets:check [adr]...` | the structure and the rules (below) for every packets file, and whether its overview is current; fails on a problem | `packets.xsd`, `packets.sch`, `overview.xsl` |
| `mise run packets:status [adr]` | every packet by phase: status, component, commit, `after`, `landed`; the ready ones marked; the count of each status | `status.xq` |
| `mise run packets:next [adr]` | the packets that can start now (everything in `after` done, no open question blocking them), with the projects their commits test; the packets in progress | `next.xq` |
| `mise run packets:show <id> [adr]` | a packet, surface, question, candidate or phase in full, as Markdown: the brief to start a packet from | `show.xq` |
| `mise run packets:refs <id> [adr]` | what refers to the id: packets waiting for it, changing it or blocked by it, candidates needing it, prose citing it; for a packet, what it waits for and changes | `refs.xq` |
| `mise run packets:surfaces [adr] [--product=name]` | the surfaces by product: breaking or not, the packets that change them, the item | `surfaces.xq` |
| `mise run packets:questions [adr]` | the open questions with their options, the recommended one marked; the decided ones by id | `questions.xq` |
| `mise run packets:overview [adr]... [--stdout]` | writes `docs/adr/NNNN-packets.md`: progress, the order as a Mermaid graph, each phase's packets, the surfaces, questions, candidates and what is out of scope | `overview.xsl` |
| `mise run packets:set <id> todo\|doing\|done [commit]` | sets a packet's status (`done` names the commit it landed in), checks the file, rewrites the overview | `set-status.xq` |

`packets.xqm` is the library the queries share (the ready packets, prose
as Markdown, text columns); `find.xq` tells the tasks which file holds an
id.

## The rules `packets:check` holds

`packets.xsd` is the structure: the elements and their order, the
enumerations (a packet's status, a surface's `breaking`, a check's
`kind`), unique ids and references to ids that exist. `packets.sch`
(Schematron, XPath 3.1) holds what a schema cannot:

- each reference names the right kind: `after` and `blocks` name
  packets, `surfaces` names surfaces, `needs` names packets or candidates;
- every surface is changed by a packet: a surface no packet names is a
  gap in the plan;
- a breaking surface (`breaking="yes"`) is changed by a packet whose
  commit has `!`;
- `after` has no cycle;
- a done packet names its commit in `landed` and waits only for done
  packets; a packet not done has no `landed`.

`packets:check` also fails when `NNNN-packets.md` is not what
`packets:overview` writes, so the page in the repository is the file's.

## Working with a packets file

- Start a packet: `mise run packets:next`, then `packets:show <id>` for
  its brief and `packets:set <id> doing`.
- Land it: commit, then `mise run packets:set <id> done <commit>` and
  commit the file and its overview with the work, or right after.
- Change a packet's text: edit the XML (one element at a time), then
  `mise run packets:overview` and `packets:check`.
- Keep every start tag on one line: `packets:set` rewrites the file
  through sxml, which writes start tags so, and the file then changes
  only where the status did.
- A new ADR's packets: copy the shape of `0022-packets.xml`; the schema's
  comments say what each element is.
