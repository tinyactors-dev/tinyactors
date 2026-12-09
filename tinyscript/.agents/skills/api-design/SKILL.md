---
name: api-design
description: Designs public APIs and writes concise decision records through an evidence-first, adversarial seven-step process. Use when designing a new public capability, revising an API boundary, deciding error states and safe defaults, or auditing an ADR that feels bloated or leaky. Not for internal refactors or bug fixes that keep the existing public contract unchanged.
---

# API Design

Design public capabilities so they are hard to misuse and never randomly fail depending on hidden internal state. Work through the seven steps below in order; do not jump from an attractive idea straight to an API signature.

## Common failure modes this prevents

- Treating an attractive claim or analogy as fact without measuring the codebase or competitors first.
- Leaving "sometimes fails" caveats (`UNSUPPORTED` when the user happened to trigger an internal code path) that force callers to understand engine internals.
- Relying on documentation warnings to stop misuse instead of enforcing boundaries through names, status codes, and safe defaults.
- Building defenses for an out-of-scope threat model while missing non-adversarial operational footguns.
- Adding a new API beside overlapping ones instead of collapsing concepts into one clear tool per job.
- Shipping an encyclopedic ADR that buries the contract under audit logs.

## Seven-step process

### 1. Challenge the motivating claim against reality

Before designing anything, check the claim that triggered the work against the actual implementation and real baselines. Verify what existing APIs really do, measure competitor or baseline behavior empirically with a small runnable script, and separate what is true today from what is assumed.

### 2. Audit the code and run a measurement spike

Inspect every struct, ownership edge, and call path the feature touches, then run a small spike on the real build to measure size, latency, or cost on representative workloads. Falsify optimistic premises immediately and replace guesses with measured numbers.

### 3. Run an independent adversarial review

Hand your findings and draft design to a fresh reviewer (or subagent with no stake in the proposal) and ask it to break every claim against the codebase. Record the exact `path:line` of every hidden invariant, coupling trap, ABI dependency, and lifecycle bug it uncovers before finalizing the API shape.

### 4. Test the "make it do everything" extension, then enforce the boundary structurally

Explicitly test whether the feature can cover the broader neighboring goal users will inevitably try to use it for (such as turning a cache into durable storage, or a local handle into a cross-process ID). When hard constraints rule that out, prove why from the code and enforce the boundary structurally so misuse fails fast and loudly:

- Choose names that match the real lifetime and scope, not an aspirational metaphor.
- Introduce a distinct status code or error type for expected operational boundaries (such as staleness on upgrade) so callers must write the recovery path explicitly.
- Make the safest scope the default in high-level bindings, requiring explicit opt-in to widen lifetime or sharing.

### 5. Match complexity to the real threat model

State the actual trust boundary in one sentence. Cut heavy validation machinery built for out-of-scope attackers, and keep the lightweight guards that prevent real non-adversarial footguns: complete ABI/version fingerprinting, config mismatches, transactional rollback on resource limits, cross-architecture determinism, and debug/CI assertions.

### 6. Collapse overlapping APIs and close adjacent ergonomic gaps

Search every caller of related existing APIs to see which mechanisms actually earn their keep. Consolidate the public story into the smallest set of orthogonal tools (one clear tool per job), demote or retire overlapping legacy paths from general guidance, and close small adjacent gaps in the surviving path (such as missing codecs or status support) that would otherwise push callers toward workarounds.

### 7. Eliminate "sometimes fails" caveats and distill the spec

List every condition under which the proposed API can refuse valid user input. Pull internal implementation details into v1 whenever leaving them out would make the feature fail unpredictably on ordinary user code; keep only refusals tied to an explicit host opt-in or physical impossibility. Then cut the ADR down to a concise spec (~150 to 250 lines) covering the measured numbers, the guarantee, the boundary guardrails, the exact public signatures and lifetimes, and the trade-offs.

## References

Read these files when you want a worked example of all seven steps applied to a real feature:

- Read `reference/adr-0026-walkthrough.md` for a step-by-step trace of how each step changed Tinyscript's session offloading API.
- Read `reference/adr-0026-before.md` to see the initial 776-line draft (bloated, database-sounding naming, untrusted-validator overhead, SCXML coupling, and four "sometimes fails" caveats).
- Read `reference/adr-0026-after.md` to see the distilled 220-line spec produced by the process.
