import * as rootEntry from '@tinyactors/tinyscript';
import * as nodeEntry from '@tinyactors/tinyscript/node';
import * as wasmEntry from '@tinyactors/tinyscript/wasm';
import type {
  BackendKind,
  CollectionStats,
  CompileOptions,
  DriveOptions,
  Engine,
  EngineFrame,
  EngineOptions,
  ExceptionInfo,
  Program,
  PromiseSettlement,
  ReloadOptions,
  Session,
  Step,
  Tinyscript,
} from '@tinyactors/tinyscript';

async function checkEntry(
  entry: typeof rootEntry | typeof nodeEntry | typeof wasmEntry,
): Promise<void> {
  const versionConst: 1 = entry.HOST_PROTOCOL_VERSION;
  const reqCode: 0 = entry.FRAME_KIND.REQUEST;
  void versionConst;
  void reqCode;

  const ts: Tinyscript = await entry.load();
  const backend: BackendKind = ts.backend;
  void backend;

  const opts: CompileOptions = { filename: 'order.ts', typescript: true, files: { 'a.ts': 'export const x = 1;' } };
  const program: Program = ts.compile('export function add(a: number, b: number) { return a + b; }', opts);
  const bytes: Uint8Array = ts.compileToBytes('export const x = 1;');
  const wasmBytes: Uint8Array = ts.compileToWASM('export const x = 1;');
  const loaded: Program = ts.loadImage(bytes);
  void wasmBytes;

  const engineOpts: EngineOptions = { workspaceBytes: 512 * 1024, hostHooks: { promiseRejection: true } };
  const engine: Engine = ts.openEngine(engineOpts);
  const session: Session = engine.openSession(program, { input: 'hello', cliArguments: ['a', new Uint8Array(1)] });

  session.call('add', [1, 2]);
  const step: Step = session.run(100_000);
  const frame: EngineFrame | null = step.frame;
  void frame;

  const stats: CollectionStats = session.collect();
  void stats;

  const snap: Uint8Array = session.offload({ collect: true, scopeKey: new Uint8Array(32) });
  session.close();

  const reloadOpts: ReloadOptions = { scopeKey: new Uint8Array(32) };
  const next: Session = engine.reload(program, snap, reloadOpts);

  const driveOpts: DriveOptions = {
    fuel: 1_000_000,
    clock: () => 1700000000000,
    onRequest: (_m, _a) => 1,
    onAsyncRequest: async (_m, _a) => 2,
  };
  await next.drive(driveOpts);

  const ex: ExceptionInfo = next.readException();
  const settled: PromiseSettlement = next.readSettled();
  void ex;
  void settled;

  const encoded: Uint8Array = entry.encodeCBOR({ ok: true });
  const decoded: unknown = entry.decodeCBOR(encoded);
  const reply: Uint8Array = entry.encodeReply(1, decoded);
  const thrown: Uint8Array = entry.encodeThrownReply(1, new Error('boom'));
  const parsed: EngineFrame = entry.decodeFrame(encoded);
  void reply;
  void thrown;
  void parsed;

  next.close();
  engine.close();
  loaded.close();
  program.close();

  const rt: Tinyscript = await entry.loadRuntime();
  void rt;
}

function checkSync(): void {
  const ts: Tinyscript = nodeEntry.open();
  const rt: Tinyscript = rootEntry.openRuntime();
  void ts;
  void rt;
}

void checkEntry;
void checkSync;
