# Statechart and I/O architecture

The charts describe protocol decisions and the lifetimes of the work that makes those decisions. External work is sent to I/O processors; it is never performed by the policy functions or hidden in a chart entry action.

## Lifecycles

| Chart | Lifetime and responsibility |
| --- | --- |
| `authorize` | One browser authorization transaction, including client resolution, authentication, consent and grant issuance. The complete transaction is bounded to 300 seconds from entry. |
| `authentication`, `google-login` | An authentication interaction, including a potentially long human wait. The Google server-to-server exchange and verification are a separately bounded operation. |
| `register`, `token`, `revoke`, `introspect`, `resource`, `userinfo` | One protocol request. A 10-second deadline bounds asynchronous work and ends pending child invocations. |
| `client-resolve`, `client-auth`, `authentication-budget`, `request-resolve`, `account`, `access-check`, `oidc-issue`, `compatibility-policy` | One invoked protocol operation. Each has a bounded lifetime and returns a result to its caller. |
| `grant-management` | An owner's browser interaction for viewing or revoking grants. Human interaction has a transaction lifetime; individual store/clock operations have shorter deadlines. |
| `maintenance`, `maintenance-cycle` | A long-running supervisor invokes one 10-second cycle actor and schedules a delayed retry or the next run. Ending a cycle cancels its processor work; idle waiting has no operation deadline. |

An authorization browser redirect or consent response does not end the transaction. Its actor remains alive only while the corresponding human interaction is pending. Successful completion, rejection, expiry and host cancellation end that lifetime and cancel its delayed events. Request deadlines use the runtime's delayed-event clock, so losing an external wall-clock reply cannot prevent a timeout.

## Time is instance data

`cfg` is configuration input. Charts do not write a sampled time back into `cfg.now`. A chart that needs multiple decisions retains its own `currentTime`; pure time-dependent policy functions receive an explicit configuration copy containing that sample. The legacy configuration field remains available to callers of those pure functions.

Wall-clock requests occur at decisions that need them:

- Registration samples issuance time after metadata validation and credential preparation.
- Authorization samples a retrieved session before deciding whether to reuse it, and samples again when recording a new session or authorization code after human interaction.
- Code and refresh redemption check validity after asynchronous verification and storage reads, before consumption or replay handling. Session-bound refresh checks use the same admission sample.
- Access-token and introspection admission samples follow signature, claim-shape and active-family checks.
- Google and Request Object temporal claims are evaluated after signature/key processing. Ordinary authorization requests do not acquire a clock dependency merely because Request Objects are supported.
- Credential issuance and key maintenance sample the time needed by their emitted messages. Compatibility only samples time when an enabled policy matches the current peer/phase and requires an expiry decision.

Client JSON and browser callbacks never provide trusted clock values. An I/O processor's clock reply is a trusted sample, not a promise that time cannot advance after the decision. In particular, a validity check before a compare-and-swap does not establish expiry atomically at the durable-write instant. The chosen project policy is admission-time validity; stronger storage-time expiration predicates would be an additional processor contract.

## Asynchronous ports and cancellation

Every external effect has a request/reply contract, apart from terminal HTTP delivery notifications. The charts handle explicit processor errors and bound replies that never arrive. Timers are scoped to the operation that owns them and cancelled on exit; late completion cannot resume an ended operation or repeat its response.

A request timeout cannot undo a store operation that already committed before its reply was lost. The store processor owns atomic insert/CAS semantics and persistence. A terminal HTTP response is a one-way delivery effect: losing it cannot be repaired by inventing a second successful protocol response. The HTTP host bounds the waiting connection and stops the associated actor on an abandoned or timed-out request, while preserving legitimate authorization pauses after a completed redirect/consent response.

A never-settling processor promise is distinct from a dropped reply. The host must allow runtime timers and mailbox work to progress independently of that promise, detach its answer when the actor ends, and provide explicit bounded settlement when an embedder needs to await finite external completion. This is a host responsibility, not a reason to introduce synchronous I/O into the charts.

## Verification and inspection

`request-lifecycle-test.mjs` uses deterministic processors and logical time to exercise dropped replies, delayed replies before the deadline, rejected delivery after completion, cancelled timers/children, never-settling maintenance work, clock-free decisions and browser-transaction expiry across the declared engines/profiles. `token-deadline-test.mjs` separately covers original correlated processor promises resolving after token timeout. The final project verification run owns these results; no claim is established by a diagram or a test name alone.

The inspector presents canonical XML, specification links and effect-free interactive chart navigation. Opening or navigating a chart must not instantiate an OAuth operation or send an I/O effect. Deployment of the processor implementations, signing-key custody, TLS termination and application authentication are stated integration contracts rather than facts inferred from deterministic fixtures.
