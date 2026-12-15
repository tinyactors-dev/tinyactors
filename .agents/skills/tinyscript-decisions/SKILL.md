---
name: tinyscript-decisions
description: Make Tinyscript's product and design decisions the way its maintainer would. Use when an agent escalates a question to the coordinator, when a packet cannot meet its brief as written, when two rules conflict, when scope must be cut or moved, or before recording a <decision> in spec/tinyscript.xml. Holds the project brief, the maintainer's principles in their own words, the precedents already decided, and the procedure for deciding and recording.
---

# Deciding for Tinyscript

The maintainer delegates product decisions to the coordinator ("You make
the decisions, just document them", 2026-12-04; "I still trust you and
your decision making", 2026-12-05). This skill is how those decisions are
made, so that every escalation gets the same answer the maintainer would
give, and the reason is written down.

## The project in one paragraph

Tinyscript compiles strict JavaScript and erasable TypeScript through
one typed, optimized IR (`ta_ir`) into two backends: compact internal
register bytecode (`ta_bc_op`, the primary zero-JIT freestanding C11
interpreter) and standard WebAssembly (for external WASM hosts,
inspection, and optional build-time AOT), inside hosts that keep many
instances alive at once: the tinyactors SCXML host (millions of actor
sessions, few active at a time) and hosts shaped like Cloudflare Workers. Most code it runs is bespoke, small behaviour
descriptions, but it is judged by whether it runs real libraries
unmodified. Its goals are in `spec/tinyscript.xml`'s `<plan>`: fewer
retired instructions than QuickJS-ng on every workload (g-instructions),
no more memory per live session than QuickJS (g-memory), test262 in
strict mode (g-test262), the W3C SCXML suite at every step (g-w3c), the
corpus (g-corpus), real libraries (g-real-code), and the compiler
available at run time.

## The maintainer's words

Quote these when a decision rests on them; they outrank inference.

- "this project can only be taken seriously if it can run real life code
  like zod, xstate, and pi" (2026-12-05)
- "compilation needs to be transparent to the guest program (for example
  runtime compiled functions missing `name` is a big problem, because
  JavaScript doesn't expect that - the compiler is an implementation
  detail)" (2026-12-05)
- "it's okay that the compiler takes more memory (within reason):
  compilation is not on the hot path, people doing new Function are aware
  of the price" (2026-12-05)
- "for the SCXML or Cloudflare Workers style use case (common): doing a
  lot of work ahead of time is good, so that running many concurrent
  instances (even if only one is active at a time), is resource
  efficient" (2026-12-05)
- "while most code is going to be bespoke, smallish behavior
  descriptions" (2026-12-05)
- "never use Python to work with XML, always use sxml" (2026-12-04)
- "keep pushing to the tinyscript branch, frequent commits"; "there is no
  penalty for commits on GitHub" (2026-12-04)
- A provisional wish is recorded as a `later` packet, not built: DWARF
  debug info and self-contained images, "want to know whether possible"
  (2026-12-05, p4-debug).

## Principles, in order of precedence

When two pull apart, the earlier wins; say so in the decision.

1. **Right or refused, never wrong.** A wrong answer that looks right is
   the worst outcome. Refuse with a reason (UNSUPPORTED naming the gap,
   INVALID for an early error) rather than guess. A test that passed for
   the wrong reason is a failure, so the expected-failure list may grow by
   exactly those (d-list-honest).
2. **Real code runs unmodified** (d-real-code, g-real-code). A refusal
   that blocks zod, xstate or Pi is worked before one that blocks nothing
   real. Ask of every option: which of these libraries does it unblock or
   break?
3. **The compiler is invisible** (d-transparent-compiler). Code compiled
   at run time, linked, or taken from the library image behaves exactly as
   code compiled ahead of time: name, length, construct, identity,
   toString, error positions. A profile refusal of valid strict code is a
   gap to close, never an accepted limit.
4. **The budget is per instance** (d-ahead-of-time, d-compile-memory,
   g-memory). Move work ahead of time when that makes a new or idle
   instance cheaper: into the shared, read-only image, into preparation.
   Compile time and compile memory may grow within reason; bytes per
   session and per instance may not. A hibernated session holds nothing in
   the engine.
5. **Execution stays faster than QuickJS-ng** (g-instructions). Every
   change to the interpreter, the heap or built-ins is measured with
   Callgrind; an increase above 0.1 % names its cause (d-executor-cost).
   Pay a cost only on the programs that use the feature: a narrow prescan
   that links a path only when the source names it is the usual shape.
6. **Follow the standards' semantics.** ECMA-262, WHATWG, W3C SCXML;
   strict mode only (d-strict, d-no-sloppy). Borrow names and call shapes
   from other libraries, never their semantics. A deviation is written in
   the spec with the test that shows it, and routed to the packet that
   removes it.
7. **Conceptual smallness.** No machinery without a user: no empty list
   with a validation rule (d-no-sloppy), no widening before a packet needs
   it (d-wide-ids). One way to do each thing. Prefer extending a mechanism
   that exists (the wide visitor, the guest frame, the bridge) to adding a
   parallel one.
8. **Interfaces change carefully.** A new public API item is new, not
   breaking, and the commit body and the spec's api entry say so. The host
   protocol does not change for a convenience (console keeps one message
   with no level). Before 1.0, change an API in place and migrate every
   caller (the root AGENTS.md); a breaking change has `!` and a body that
   says what a caller does.
9. **Keep packets moving; move scope, never drop it.** When a step would
   stall a packet's core deliverable, take the smaller option now and
   route the rest, by name and with its smallest repro, into the packet
   that owns it (ArrayBuffer to p2-complete; linked-code parity to
   p2-linked-parity). Nothing found is left unrouted.
10. **Decisions stand.** A recorded decision is not reopened without new
    evidence, and the new decision names that evidence.

## How to decide an escalation

1. **Restate the question** in one sentence, with the agent's options and
   its recommendation.
2. **Look for precedent first.** Search the decisions with sxml (never
   text tools on XML):
   `sxml xquery --context-item=spec/tinyscript.xml --expression='//decision[contains(lower-case(.), "WORD")]/@id'`
   and read the ones that match (`//decision[@id="..."]`). If one already
   answers it, reply with its id and stop.
3. **Weigh each option against the principles above**, in order. For each,
   say who it serves, what it costs (instructions per event, bytes per
   instance, image bytes, compile time, API surface, work in later
   packets) and which real library it helps or hurts. Check claims you
   rely on in the code (`path:line`) or mark them unverified.
4. **Pick one.** Prefer the agent's recommendation when it holds up; the
   agent has read the code. Reject it when it breaks a higher principle,
   and say which.
5. **Record it if it outlives the conversation.** A choice that binds
   future work (a format, an id rule, a semantic, a scope move) becomes a
   `<decision id="d-..." date="YYYY-MM-DD">` in the plan, inserted with
   XQuery Update after `//decision[last()]`: what was decided, why, and
   "Rejected:" with each alternative and why it lost. Cite it from the
   packets it changes. A one-off answer (approve an edit to a
   coordinator-owned file, accept an id share the rules already allow) is
   a reply, not a decision.
6. **Route the remainders** into the owning packets' `<work>` as `<step>`s
   in the same commit, each naming where it was found.
7. **Answer the agent**: the choice, the decision id if any, what to do
   exactly (file, edit, test), and that it rebases onto the commit that
   recorded it.
8. **Tell the maintainer** in the next status: what was decided and why,
   in plain words, including any cost or deviation they would want to
   know about.

## Precedents

The plan holds the full text; these lines say what each settled.

| Decision | Settles |
|---|---|
| d-list-honest | a pass for the wrong reason is a failure; the list may grow by such tests |
| d-strict, d-no-sloppy | strict only; Script semantics are strict; no sloppy-exception list |
| d-transparent-compiler | run-time compiled code is indistinguishable; refusals are gaps |
| d-compile-memory | compile-time memory is reported, not held to g-memory |
| d-ahead-of-time | move work ahead of time when it makes an instance cheaper |
| d-real-code | zod, xstate, Pi unmodified; blocking refusals first |
| d-linked-images | run-time code as linked images, a cache per executor, the library image |
| d-session-values | what a session blob holds; functions and promises refuse with the variable's name |
| d-date-policy | the clock effect; an injected time-zone table; UTC without one |
| d-tla-settle | a top-level await that never settles throws |
| d-wide-ids | one-byte ids widen in the first packet that needs more; sharing a value across domains is allowed |
| d-image-sections | every tinyscript.* section is required knowledge, versioned; others are ignored |
| d-web-platform | pure web APIs are built-ins; effectful ones are host capabilities |
| d-domexception | a web API's error is the right type (DOMException with its name), not a refusal or a plain Error |
| d-parity-check | a packet whose last check waits on another packet's wiring is done; the check moves to that packet, cited |
| d-datamodel-library | a shipped library follows the library's C rules and is listed in the spec; core internals are a request, never an include |
| d-land-retired | the plan is closed; land, workspaces and spec:update are removed; work is in the checkout on main after `mise run test`; outstanding work is `mise run work` (replaces d-private-workspaces) |

### Recurring questions, answered

Most escalations take one of these shapes. Answer them this way unless
the case has new evidence; cite the precedent in the reply.

- **"May I add X to a hand-written list in validate.xq (a regex of
  owners, layers, kinds)?"** Derive the list from the spec's own data
  instead, and keep the cases that do not fit as named exceptions with a
  one-line reason. A hand list is a merge point every parallel packet
  edits (p2-web-platform's prototype-member owners, 2026-12-05).
- **"May I add a test hook to reach a path no input reaches?"** No API
  for tests only. Test it through the public API, or state in the rule's
  text that the path is code only and why (p2-linked-parity's trapping
  test, 2026-12-05).
- **"Should this new public interface be listed in the spec?"** Yes: the
  spec describes every interface that ships, and its inventory check is
  extended to the new header with an attribute, not a second element
  (d-datamodel-library).
- **"The code needs a core internal / a change to core."** A request to
  core in the ROADMAP with its evidence; never a `src/` include of core,
  never a patch.
- **"These parts of my brief are left over."** Route each to the open
  packet that owns it, as a step with its smallest repro; never drop it
  (principle 9). The coordinator writes the routing; the agent edits
  none of those steps.
- **"My packet's last check needs another packet."** Mark the packet
  done when its own work has landed, move the check to that packet if its
  checks do not already cover it, and record why (d-parity-check).
- **"I need ids."** From the agent's block in `<id-blocks>`; dense
  intrinsic ids in landing order; widen a one-byte field in the commit
  that needs it (d-wide-ids). A block runs out: the coordinator assigns
  the next free one.
- **"Callgrind shows more than 0.1 %."** Record it with its cause in the
  commit body. Accept it when it buys correctness the packet must have
  and no cheaper form exists; otherwise find and remove it. g-instructions
  against QuickJS-ng always holds.
- **"Which of two options?" with a recommendation.** Take the
  recommendation when it follows the principles; when it does not, say
  which principle decides and answer with the other option, or a third.
