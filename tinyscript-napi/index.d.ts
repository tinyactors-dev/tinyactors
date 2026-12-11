// @tinyactors/tinyscript: Tinyscript, a freestanding JavaScript and TypeScript
// compiler and isolated runtime with fuel preemption, host protocol v1, and
// session offloading.
//
// Shared declaration for ".", "./node" (native Node-API addon), and "./wasm"
// (zero-import WebAssembly for browsers, Workers, Node.js 22+, and Bun).

/** Host protocol version spoken by the runtime (spec/host-protocol.xml). */
export const HOST_PROTOCOL_VERSION: 1;

/** Host protocol v1 CBOR frame tags. */
export const FRAME_KIND: Readonly<{
  readonly REQUEST: 0;
  readonly ASYNC_REQUEST: 1;
  readonly REPLY: 2;
  readonly THROWN_REPLY: 3;
  readonly NOTIFICATION: 4;
}>;

/**
 * Load a full Tinyscript instance (compiler + runtime).
 *
 * - `@tinyactors/tinyscript` (`"."`): uses the native Node-API addon on supported
 *   Node.js / Bun platforms and falls back to bundled WebAssembly on unsupported
 *   platforms or in browsers (or when a custom WebAssembly `source` is passed).
 * - `@tinyactors/tinyscript/node`: loads the native Node-API addon (`source` must be omitted).
 * - `@tinyactors/tinyscript/wasm`: instantiates `tinyscript.wasm` (or `source`), creating
 *   an independent WebAssembly instance with its own linear memory.
 */
export function load(
  source?: URL | string | Response | PromiseLike<Response> | BufferSource | WebAssembly.Module,
): Promise<Tinyscript>;

/**
 * Load a runtime-only Tinyscript instance (precompiled `.tsb` images only,
 * without compiling source code).
 *
 * On `@tinyactors/tinyscript/wasm` (and browser default `"."`), instantiates the
 * smaller `tinyscript-runtime.wasm` binary. On `@tinyactors/tinyscript/node`,
 * opens a native runtime-only handle that refuses compilation.
 */
export function loadRuntime(
  source?: URL | string | Response | PromiseLike<Response> | BufferSource | WebAssembly.Module,
): Promise<Tinyscript>;

/**
 * Synchronously open a full native Node-API Tinyscript instance (compiler + runtime).
 * Available on `@tinyactors/tinyscript/node` and on `@tinyactors/tinyscript` when the
 * native addon is installed; throws `TinyscriptError` (`kind === 'unsupported'`) on
 * `@tinyactors/tinyscript/wasm` (use `await load()` instead).
 */
export function open(): Tinyscript;

/**
 * Synchronously open a runtime-only native Node-API Tinyscript instance (for
 * precompiled `.tsb` images). Available on `@tinyactors/tinyscript/node` and on
 * `@tinyactors/tinyscript` when the native addon is installed; throws
 * `TinyscriptError` (`kind === 'unsupported'`) on `@tinyactors/tinyscript/wasm`.
 */
export function openRuntime(): Tinyscript;

export type BackendKind = 'node' | 'wasm';

export type StepStatus =
  | 'done'
  | 'yield'
  | 'effect'
  | 'notify'
  | 'waiting'
  | 'suspended'
  | 'thrown'
  | 'trap'
  | 'limit'
  | 'unsupported';

export type TinyscriptErrorKind =
  | 'compile'
  | 'invalid'
  | 'unsupported'
  | 'limit'
  | 'stale'
  | 'trap'
  | 'thrown';

export type EngineFrame =
  | {
      readonly kind: 'request';
      readonly kindCode: 0;
      readonly requestID: number | bigint;
      readonly method: string;
      readonly args: unknown[];
    }
  | {
      readonly kind: 'async-request';
      readonly kindCode: 1;
      readonly requestID: number | bigint;
      readonly method: string;
      readonly args: unknown[];
    }
  | {
      readonly kind: 'notification';
      readonly kindCode: 4;
      readonly requestID: 0;
      readonly method: string;
      readonly args: unknown[];
    };

export interface Step {
  readonly status: StepStatus;
  readonly instructions: number;
  readonly requestID: number;
  /** Raw host protocol v1 CBOR frame on `'effect'` or `'notify'`, else `null`. */
  readonly frameBytes: Uint8Array | null;
  /** Decoded host protocol v1 frame on `'effect'` or `'notify'`, else `null`. */
  readonly frame: EngineFrame | null;
  /** Feature explanation on `'unsupported'`, else `null`. */
  readonly reason: string | null;
}

export interface CollectionStats {
  readonly beforeBytes: number;
  readonly afterBytes: number;
  readonly liveHandles: number;
}

export interface ExceptionInfo {
  readonly name: string;
  readonly message: string;
  readonly file: string;
  readonly line: number;
  readonly column: number;
}

export type PromiseSettlement =
  | { readonly state: 'pending' }
  | { readonly state: 'fulfilled'; readonly value: unknown }
  | {
      readonly state: 'rejected';
      readonly value: unknown;
      readonly reasonName: string;
      readonly reasonMessage: string;
    };

export interface CompileOptions {
  /** Source filename; `.ts`, `.mts`, and `.cts` enable TypeScript parsing. Default `'main.js'` (or `'main.ts'` when `typescript: true`). */
  filename?: string;
  /** Shorthand to default `filename` to `'main.ts'`. */
  typescript?: boolean;
  /** Additional importable files (relative modules, `package.json`, etc.) for closed-world compilation. */
  files?: Record<string, string | Uint8Array>;
  /** Compile the source as a classic script entry exported under `'main'` or the given name. */
  script?: boolean | string;
  /** Include source positions (`tinyscript.positions`) for exception locations. Default `true`. */
  debug?: boolean;
}

export interface HostHooks {
  /** Emit `[4, "promise.rejection", entries]` notifications for unhandled/late-handled rejections. */
  promiseRejection?: boolean;
  /** Ask `[0, id, "compiler.allow", [kind, params, body, realm]]` before dynamic code compilation. */
  compileStrings?: boolean;
}

export interface EngineOptions {
  /** Engine workspace bytes for value stack and frames (minimum 256 KiB, default 512 KiB). */
  workspaceBytes?: number;
  /** LRU cache bytes for runtime compilation (`eval`, `new Function`, `tinyscript:compiler`). Default 2 MiB when `hasCompiler`, 0 otherwise. */
  compileCacheBytes?: number;
  /** Maximum guest call stack depth. Default 0 (Tinyscript's default 10,000). */
  maxCallDepth?: number;
  /** Host protocol outbound frame buffer bytes. Default 64 KiB. */
  hostPacketBytes?: number;
  /** Host protocol CBOR conversion scratch bytes. Default 512 KiB. */
  hostScratchBytes?: number;
  /** Optional ECMA-262 host hooks reported through the host protocol. */
  hostHooks?: HostHooks;
}

export interface TimeZoneTransition {
  /** Milliseconds since the Unix epoch (UTC), ascending. */
  instant: number | bigint;
  /** Milliseconds local time is ahead of UTC from `instant` onward. */
  offset: number;
}

export interface TimeZoneRules {
  /** Milliseconds local time is ahead of UTC before the first transition. */
  initialOffset: number;
  transitions?: readonly TimeZoneTransition[];
}

export interface SessionOptions {
  /** Maximum session heap bytes (0 = unbounded up to host/WebAssembly memory). Default 0. */
  maxHeapBytes?: number;
  /** Program input (`args[0]`), borrowed until module start ends. */
  input?: string | Uint8Array;
  /** Command-line arguments exposed to the program's module start. */
  cliArguments?: readonly (string | Uint8Array)[];
  /** Local time-zone rules for `Date`. Default UTC. */
  timeZone?: TimeZoneRules;
}

export interface OffloadOptions {
  /** Optional 32-byte key authenticating the offload with HMAC-SHA-256 (reload requires the same key). */
  scopeKey?: Uint8Array;
  /** Collect garbage before serializing (default `true`). Pass `false` for `TA_TINYSCRIPT_OFFLOAD_NO_COLLECT`. */
  collect?: boolean;
}

export interface ReloadOptions {
  /** Maximum session heap bytes (0 = unbounded up to host/WebAssembly memory). Default 0. */
  maxHeapBytes?: number;
  /** 32-byte key matching the `scopeKey` passed to `session.offload()`. */
  scopeKey?: Uint8Array;
  /** Local time-zone rules for `Date`. Default UTC. */
  timeZone?: TimeZoneRules;
}

export interface ResumeOptions {
  /** Completion kind: `'next'` (default), `'return'`, or `'throw'`. */
  kind?: 'next' | 'return' | 'throw';
  /** Value sent into the suspended generator. */
  value?: unknown;
}

export interface TimerHooks {
  /** Schedule a callback after `delayMs` milliseconds and return a handle for `cancel`. */
  set(delayMs: number, fire: () => void): unknown;
  /** Cancel a timer previously returned by `set`. */
  cancel?(handle: unknown): void;
}

export interface DriveOptions {
  /** Total instruction budget across all slices. Default `10_000_000`. */
  fuel?: number;
  /** Optional per-slice instruction budget for cooperative yielding between slices. */
  sliceFuel?: number;
  /** Called after each slice yield when `sliceFuel` is set. */
  onYield?: (instructionsUsed: number) => void | Promise<void>;
  /** Answers `clock.now` (epoch milliseconds). Required if guest code calls `Date.now()` / `new Date()`. */
  clock?: () => number;
  /** Answers `random.next` (number in `[0, 1)`). Required if guest code calls `Math.random()`. */
  random?: () => number;
  /** Receives `console.write` notifications (`console.log`, `warn`, `error`). */
  console?: (text: string, raw: number | bigint | Uint8Array) => void;
  /** Answers `timer.set` and `timer.cancel` (`setTimeout` / `clearTimeout`). */
  timers?: TimerHooks;
  /** Answers synchronous `tinyscript:host` `request(method, args)` calls. */
  onRequest?: (method: string, args: unknown[], requestID: number | bigint) => unknown;
  /** Answers asynchronous `tinyscript:host` `requestAsync(method, args)` calls. */
  onAsyncRequest?: (method: string, args: unknown[], requestID: number | bigint) => unknown | Promise<unknown>;
  /** Receives one-way notifications (`notify`, `console.write`, `timer.cancel`, `promise.rejection`). */
  onNotify?: (method: string, args: unknown[]) => void;
  /** Receives `promise.rejection` notification entries when `hostHooks.promiseRejection` is enabled. */
  onPromiseRejection?: (entries: unknown[]) => void;
  /** Answers `compiler.allow` requests when `hostHooks.compileStrings` is enabled. */
  onCompileAllow?: (kind: string, params: string, body: string, realm: number) => boolean | 'cache';
  /** Whether to wait for pending timers after a non-promise export finishes. Default `true`. */
  drainTimers?: boolean;
}

export class Tinyscript {
  /** Which backend executes this instance (`'node'` for native Node-API, `'wasm'` for WebAssembly). */
  readonly backend: BackendKind;
  /** Tinyscript library version (e.g. `"0.1.0"`). */
  readonly version: string;
  /** Host protocol version spoken by the runtime (`1`). */
  readonly hostProtocolVersion: number;
  /** `true` when compilation is enabled, `false` for runtime-only instances. */
  readonly hasCompiler: boolean;

  /** Compile JavaScript or TypeScript source to register bytecode and open a reusable `Program`. */
  compile(source: string, options?: CompileOptions): Program;
  /** Compile JavaScript or TypeScript source to a `.tsb` bytecode image without opening a `Program`. */
  compileToBytes(source: string, options?: CompileOptions): Uint8Array;
  /** Compile JavaScript or TypeScript source to a standard WebAssembly module (`TA_TINYSCRIPT_TARGET_WASM`). */
  compileToWASM(source: string, options?: CompileOptions): Uint8Array;
  /** Open a precompiled `.tsb` bytecode image as an immutable `Program`. */
  loadImage(image: Uint8Array): Program;
  /** Open a serialized execution engine shared by sessions on this instance. */
  openEngine(options?: EngineOptions): Engine;
}

export class Program {
  /** Whether `close()` has been called. */
  readonly closed: boolean;
  /** A copy of the compiled `.tsb` bytecode image. */
  readonly image: Uint8Array;
  /** Return the program's register bytecode disassembly. */
  disassemble(): string;
  /** Release the program after all sessions opened from it are closed. */
  close(): void;
  [Symbol.dispose](): void;
}

export class Engine {
  /** Whether `close()` has been called. */
  readonly closed: boolean;
  /** Open a fresh isolated guest session of `program` on this engine. */
  openSession(program: Program, options?: SessionOptions): Session;
  /** Reload an offloaded session image into a new session on this engine in its exact paused state. */
  reload(program: Program, offload: Uint8Array, options?: ReloadOptions): Session;
  /** Close the engine after all sessions on it are closed. */
  close(): void;
  [Symbol.dispose](): void;
}

export class Session {
  /** Whether `close()` has been called. */
  readonly closed: boolean;
  /** Queue a call to a compiled export (or module start when `name` is `""` or omitted). */
  call(name?: string, args?: readonly unknown[]): void;
  /** Execute up to `fuel` instructions and return the next stop condition. */
  run(fuel: number | bigint): Step;
  /** Deliver a host protocol v1 value reply `[2, requestID, value]`. */
  reply(requestID: number | bigint, value?: unknown): void;
  /** Deliver a host protocol v1 thrown reply `[3, requestID, error]`. */
  replyThrow(requestID: number | bigint, error: unknown): void;
  /** Deliver a raw host protocol v1 CBOR reply frame. */
  replyFrame(frame: Uint8Array): void;
  /** Resume a suspended generator with a `next`, `return`, or `throw` completion. */
  resume(requestID: number | bigint, options?: ResumeOptions): void;
  /** Unwind an in-flight, yielded, effect-parked, waiting, or suspended call without running guest code. */
  cancel(): void;
  /** Start queued promise microtasks. Returns `true` if jobs were started (drive with `run()`), `false` if none were queued. */
  runJobs(): boolean;
  /** Mark an explicit ECMAScript job boundary, clearing WeakRef keep-alives. */
  endJob(): void;
  /** Run mark-compact garbage collection on the session's heap. */
  collect(): CollectionStats;
  /** Read a `done` result, `suspended` yield, or `thrown` value as a JavaScript value. */
  readResult(): unknown;
  /** Read a `done` result, `suspended` yield, or `thrown` value as raw host protocol v1 CBOR bytes. */
  readResultCBOR(): Uint8Array;
  /** Read the uncaught exception's name, message, and source location after `thrown`. */
  readException(): ExceptionInfo;
  /** Inspect the settlement of a `done` call's returned promise. */
  readSettled(): PromiseSettlement;
  /** Serialize the session in any non-trapped state into ephemeral offload bytes without stopping it. */
  offload(options?: OffloadOptions): Uint8Array;
  /** Drive a queued call through fuel slices, host protocol hooks, timers, and promise jobs to completion. */
  drive(options?: DriveOptions): Promise<unknown>;
  /** Detach the session from its engine and release its heap. */
  close(): void;
  [Symbol.dispose](): void;
}

export class CBORError extends Error {}

export class TinyscriptError extends Error {
  readonly kind: TinyscriptErrorKind;
  readonly status: string;
  readonly reason: string;
  readonly source: string;
  readonly offset: number;
  readonly line: number;
  readonly column: number;
  readonly exception: ExceptionInfo | null;
  readonly value: unknown;
}

/** Encode a JavaScript value into strict definite-length minimal host protocol v1 CBOR. */
export function encodeCBOR(value: unknown): Uint8Array;
/** Decode strict definite-length minimal host protocol v1 CBOR into a JavaScript value. */
export function decodeCBOR(bytes: Uint8Array): unknown;
/** Encode a host protocol v1 value reply frame `[2, requestID, value]`. */
export function encodeReply(requestID: number | bigint, value?: unknown): Uint8Array;
/** Encode a host protocol v1 thrown reply frame `[3, requestID, error]`. */
export function encodeThrownReply(requestID: number | bigint, error: unknown): Uint8Array;
/** Decode and validate an engine-to-host protocol v1 CBOR frame. */
export function decodeFrame(bytes: Uint8Array): EngineFrame;
