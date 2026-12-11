// WebAssembly loader and driver for @tinyactors/tinyscript/wasm (and browser default).
// Works in Node.js 22+, Bun, browsers, and Workers with zero WebAssembly host imports.
import {
  STATUS_CODE,
  TinyscriptError,
  diagnosticToError,
  statusName,
} from '../../lib/shared.mjs';

const BigIntCtor = BigInt;
const Uint8ArrayCtor = Uint8Array;
const Uint32ArrayCtor = Uint32Array;
const DataViewCtor = DataView;
const PromiseCtor = Promise;
const TypeErrorCtor = TypeError;
const URLCtor = URL;
const WebAssemblyObj = WebAssembly;
const u8Set = Uint8Array.prototype.set;
const u8Slice = Uint8Array.prototype.slice;
const u8Subarray = Uint8Array.prototype.subarray;
const utf8Decoder = new TextDecoder('utf-8');

const RELOAD_HEADER_BYTES = 40;
const RESUME_HEADER_BYTES = 8;

// Built-in module name hidden from static bundler analysis; browsers never take the file: branch.
const NODE_FS = 'node:fs/promises';

const bundledFullURL = () => new URLCtor('../tinyscript.wasm', import.meta.url);
const bundledRuntimeURL = () => new URLCtor('../tinyscript-runtime.wasm', import.meta.url);

async function compileModule(source, fallbackURL) {
  if (source instanceof WebAssemblyObj.Module) return source;
  if (source === undefined || source instanceof URLCtor || typeof source === 'string') {
    const url = source === undefined ? fallbackURL() : new URLCtor(source, import.meta.url);
    if (url.protocol === 'file:') {
      const { readFile } = await import(/* @vite-ignore */ /* webpackIgnore: true */ NODE_FS);
      return WebAssemblyObj.compile(await readFile(url));
    }
    source = fetch(url);
  }
  if (source instanceof PromiseCtor) source = await source;
  if (typeof Response !== 'undefined' && source instanceof Response) {
    if (!source.ok) {
      throw new TinyscriptError({
        kind: 'invalid',
        status: 'invalid',
        reason: `tinyscript.wasm: ${source.status} ${source.statusText} for ${source.url}`,
      });
    }
    if (WebAssemblyObj.compileStreaming) {
      try {
        return await WebAssemblyObj.compileStreaming(source.clone());
      } catch {
        // Fallback when a server does not send application/wasm.
      }
    }
    return WebAssemblyObj.compile(await source.arrayBuffer());
  }
  return WebAssemblyObj.compile(source);
}

function u64ToNumber(low, high) {
  return Number((BigIntCtor(high >>> 0) << 32n) | BigIntCtor(low >>> 0));
}

function createWASMDriver(module) {
  const instance = new WebAssemblyObj.Instance(module, {});
  const exports = instance.exports;
  let busy = false;

  const enter = () => {
    if (busy) throw new TypeErrorCtor('Tinyscript instance is already executing a call');
    busy = true;
  };
  const leave = () => {
    busy = false;
  };
  const memoryBytes = () => new Uint8ArrayCtor(exports.memory.buffer);
  const infoWords = () => new Uint32ArrayCtor(exports.memory.buffer, exports.ts_js_info(), 16);
  const scratch = (size) => {
    const pointer = exports.ts_js_scratch(size);
    if (pointer === 0) {
      throw new TinyscriptError({ kind: 'limit', status: 'limit', reason: 'out of WebAssembly memory' });
    }
    return pointer;
  };
  const writeScratch = (bytes, offset = 0) => {
    const pointer = scratch(offset + bytes.length);
    if (bytes.length > 0) u8Set.call(memoryBytes(), bytes, pointer + offset);
    return pointer;
  };
  const readOutputCopy = () => {
    const length = exports.ts_js_output_length();
    if (length === 0) return new Uint8ArrayCtor(0);
    const pointer = exports.ts_js_output_pointer();
    return u8Slice.call(memoryBytes(), pointer, pointer + length);
  };
  const readOutputSlice = (offset, length) => {
    if (length === 0) return new Uint8ArrayCtor(0);
    const pointer = exports.ts_js_output_pointer();
    return u8Subarray.call(memoryBytes(), pointer + offset, pointer + offset + length);
  };
  const diagnosticError = (fallbackKind, fallbackReason) => {
    const info = infoWords();
    const code = info[0];
    const offset = info[2];
    const messageOffset = info[3];
    const messageLength = info[4];
    const nameOffset = info[5];
    const nameLength = info[6];
    const reasonText = messageLength > 0 ? utf8Decoder.decode(readOutputSlice(messageOffset, messageLength)) : '';
    const sourceName = nameLength > 0 ? utf8Decoder.decode(readOutputSlice(nameOffset, nameLength)) : '';
    return diagnosticToError(code, fallbackKind, fallbackReason, reasonText, sourceName, offset);
  };
  const stageTimeZone = (timeZone) => {
    if (!timeZone) return;
    const transitions = timeZone.transitions;
    if (transitions.length > 0) {
      const pointer = scratch(transitions.length * 16);
      const view = new DataViewCtor(exports.memory.buffer, pointer, transitions.length * 16);
      for (let index = 0; index < transitions.length; index += 1) {
        view.setBigInt64(index * 16, transitions[index].instant, true);
        view.setInt32(index * 16 + 8, transitions[index].offset, true);
        view.setInt32(index * 16 + 12, 0, true);
      }
    }
    const status = exports.ts_js_session_stage_time_zone(timeZone.initialOffset | 0, transitions.length);
    if (status !== STATUS_CODE.OK) {
      const name = statusName(status);
      throw new TinyscriptError({ kind: name, status: name, reason: 'failed to stage timeZone rules' });
    }
  };

  exports.ts_js_version();
  const ver = infoWords();
  const version = `${ver[0]}.${ver[1]}.${ver[2]}`;
  const hostProtocolVersion = ver[3];
  const hasCompiler = ver[4] !== 0;

  return {
    backend: 'wasm',
    version,
    hostProtocolVersion,
    hasCompiler,

    compile(request) {
      enter();
      try {
        exports.ts_js_compile_reset();
        try {
          for (let index = 0; index < request.sources.length; index += 1) {
            const entry = request.sources[index];
            const pointer = scratch(entry.name.length + entry.text.length);
            const memory = memoryBytes();
            u8Set.call(memory, entry.name, pointer);
            u8Set.call(memory, entry.text, pointer + entry.name.length);
            const status = exports.ts_js_compile_add_file(entry.name.length, entry.text.length, 1);
            if (status !== STATUS_CODE.OK) {
              const name = statusName(status);
              throw new TinyscriptError({ kind: name, status: name, reason: 'failed to stage source for compilation' });
            }
          }
          for (let index = 0; index < request.files.length; index += 1) {
            const entry = request.files[index];
            const pointer = scratch(entry.name.length + entry.text.length);
            const memory = memoryBytes();
            u8Set.call(memory, entry.name, pointer);
            u8Set.call(memory, entry.text, pointer + entry.name.length);
            const status = exports.ts_js_compile_add_file(entry.name.length, entry.text.length, 0);
            if (status !== STATUS_CODE.OK) {
              const name = statusName(status);
              throw new TinyscriptError({ kind: name, status: name, reason: 'failed to stage file for compilation' });
            }
          }
          for (let index = 0; index < request.scripts.length; index += 1) {
            const entry = request.scripts[index];
            const declareBytes = entry.declareName ?? new Uint8ArrayCtor(0);
            const pointer = scratch(entry.exportName.length + declareBytes.length);
            const memory = memoryBytes();
            u8Set.call(memory, entry.exportName, pointer);
            if (declareBytes.length > 0) u8Set.call(memory, declareBytes, pointer + entry.exportName.length);
            const status = exports.ts_js_compile_script_entry(entry.source, entry.exportName.length, declareBytes.length);
            if (status !== STATUS_CODE.OK) {
              const name = statusName(status);
              throw new TinyscriptError({ kind: name, status: name, reason: 'failed to stage script entry' });
            }
          }
          const status = exports.ts_js_compile_run(request.entrySource, request.target, request.debug);
          if (status !== STATUS_CODE.OK) {
            throw diagnosticError('compile', 'compilation failed');
          }
          return readOutputCopy();
        } finally {
          exports.ts_js_compile_reset();
        }
      } finally {
        leave();
      }
    },

    programOpen(imageCopy) {
      enter();
      try {
        writeScratch(imageCopy);
        const handle = exports.ts_js_program_open(imageCopy.length);
        if (handle === 0) throw diagnosticError('invalid', 'failed to open compiled image');
        return handle;
      } finally {
        leave();
      }
    },

    programClose(handle) {
      enter();
      try {
        exports.ts_js_program_close(handle);
      } finally {
        leave();
      }
    },

    programDisassemble(handle) {
      enter();
      try {
        const status = exports.ts_js_program_disassemble(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'failed to disassemble program' });
        }
        return utf8Decoder.decode(readOutputCopy());
      } finally {
        leave();
      }
    },

    engineOpen(opts) {
      enter();
      try {
        const pointer = scratch(24);
        const view = new DataViewCtor(exports.memory.buffer, pointer, 24);
        view.setUint32(0, opts.workspaceBytes, true);
        view.setUint32(4, opts.compileCacheBytes, true);
        view.setUint32(8, opts.maxCallDepth, true);
        view.setUint32(12, opts.hostPacketBytes, true);
        view.setUint32(16, opts.hostScratchBytes, true);
        view.setUint32(20, opts.hostHooks, true);
        const handle = exports.ts_js_engine_open();
        if (handle === 0) {
          const name = statusName(infoWords()[0]);
          throw new TinyscriptError({ kind: name, status: name, reason: 'failed to open engine' });
        }
        return handle;
      } finally {
        leave();
      }
    },

    engineClose(handle) {
      enter();
      try {
        const status = exports.ts_js_engine_close(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'failed to close engine' });
        }
      } finally {
        leave();
      }
    },

    sessionOpen(engineHandle, programHandle, opts) {
      enter();
      try {
        exports.ts_js_session_stage_reset();
        try {
          if (opts.input !== null) {
            writeScratch(opts.input);
            const status = exports.ts_js_session_stage_input(opts.input.length);
            if (status !== STATUS_CODE.OK) {
              const name = statusName(status);
              throw new TinyscriptError({ kind: name, status: name, reason: 'failed to stage session input' });
            }
          }
          if (opts.cliArguments !== null) {
            for (let index = 0; index < opts.cliArguments.length; index += 1) {
              const argBytes = opts.cliArguments[index];
              writeScratch(argBytes);
              const status = exports.ts_js_session_stage_cli_argument(argBytes.length);
              if (status !== STATUS_CODE.OK) {
                const name = statusName(status);
                throw new TinyscriptError({ kind: name, status: name, reason: 'failed to stage CLI argument' });
              }
            }
          }
          stageTimeZone(opts.timeZone);
          const handle = exports.ts_js_session_open(engineHandle, programHandle, opts.maxHeapBytes);
          if (handle === 0) {
            const name = statusName(infoWords()[0]);
            throw new TinyscriptError({ kind: name, status: name, reason: 'failed to open session' });
          }
          return handle;
        } catch (error) {
          exports.ts_js_session_stage_reset();
          throw error;
        }
      } finally {
        leave();
      }
    },

    sessionReload(engineHandle, programHandle, opts) {
      enter();
      try {
        exports.ts_js_session_stage_reset();
        try {
          stageTimeZone(opts.timeZone);
          const pointer = scratch(RELOAD_HEADER_BYTES + opts.image.length);
          const view = new DataViewCtor(exports.memory.buffer, pointer, RELOAD_HEADER_BYTES);
          view.setUint32(0, opts.maxHeapBytes, true);
          view.setUint32(4, opts.scopeKey !== null ? 1 : 0, true);
          const memory = memoryBytes();
          if (opts.scopeKey !== null) u8Set.call(memory, opts.scopeKey, pointer + 8);
          u8Set.call(memory, opts.image, pointer + RELOAD_HEADER_BYTES);
          const handle = exports.ts_js_session_reload(engineHandle, programHandle, opts.image.length);
          if (handle === 0) throw diagnosticError('invalid', 'failed to reload session');
          return handle;
        } catch (error) {
          exports.ts_js_session_stage_reset();
          throw error;
        }
      } finally {
        leave();
      }
    },

    sessionClose(handle) {
      enter();
      try {
        const status = exports.ts_js_session_close(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'failed to close session' });
        }
      } finally {
        leave();
      }
    },

    sessionOffload(handle, opts) {
      enter();
      try {
        if (opts.scopeKey !== null) writeScratch(opts.scopeKey);
        const status = exports.ts_js_session_offload(handle, opts.flags, opts.scopeKey !== null ? 1 : 0);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'failed to offload session' });
        }
        return readOutputCopy();
      } finally {
        leave();
      }
    },

    sessionCall(handle, opts) {
      enter();
      try {
        const total = 4 + opts.name.length + opts.cborArgs.length;
        const pointer = scratch(total);
        const view = new DataViewCtor(exports.memory.buffer, pointer, 4);
        view.setUint32(0, opts.argumentCount, true);
        const memory = memoryBytes();
        if (opts.name.length > 0) u8Set.call(memory, opts.name, pointer + 4);
        if (opts.cborArgs.length > 0) u8Set.call(memory, opts.cborArgs, pointer + 4 + opts.name.length);
        const status = exports.ts_js_call(handle, opts.name.length, opts.cborArgs.length);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({
            kind: name,
            status: name,
            reason: opts.exportName ? `failed to call export "${opts.exportName}"` : 'failed to call module start',
          });
        }
      } finally {
        leave();
      }
    },

    sessionRun(handle, fuel) {
      const fuelLow = Number(fuel & 0xffffffffn);
      const fuelHigh = Number((fuel >> 32n) & 0xffffffffn);
      enter();
      try {
        const statusCode = exports.ts_js_run(handle, fuelLow, fuelHigh);
        const info = infoWords();
        const instructions = u64ToNumber(info[2], info[3]);
        const requestID = u64ToNumber(info[4], info[5]);
        const messageLength = info[6];
        const rawBytes = messageLength > 0 ? readOutputCopy() : null;
        return { statusCode, instructions, requestID, rawBytes };
      } finally {
        leave();
      }
    },

    sessionReply(handle, frame) {
      enter();
      try {
        if (frame.length > 0) writeScratch(frame);
        const status = exports.ts_js_reply(handle, frame.length);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'reply refused by session' });
        }
      } finally {
        leave();
      }
    },

    sessionResume(handle, opts) {
      enter();
      try {
        const cborLength = opts.cborBytes ? opts.cborBytes.length : 0;
        const pointer = scratch(RESUME_HEADER_BYTES + cborLength);
        const view = new DataViewCtor(exports.memory.buffer, pointer, RESUME_HEADER_BYTES);
        view.setBigUint64(0, opts.requestID, true);
        if (cborLength > 0) u8Set.call(memoryBytes(), opts.cborBytes, pointer + RESUME_HEADER_BYTES);
        const status = exports.ts_js_resume(handle, opts.kindCode, cborLength);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'resume refused by session' });
        }
      } finally {
        leave();
      }
    },

    sessionCancel(handle) {
      enter();
      try {
        const status = exports.ts_js_cancel(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'cancel failed' });
        }
      } finally {
        leave();
      }
    },

    sessionRunJobs(handle) {
      enter();
      try {
        const status = exports.ts_js_run_jobs(handle);
        if (status === STATUS_CODE.OK) return true;
        if (status === STATUS_CODE.DONE) return false;
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'runJobs refused by session' });
      } finally {
        leave();
      }
    },

    sessionEndJob(handle) {
      enter();
      try {
        const status = exports.ts_js_end_job(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'endJob refused by session' });
        }
      } finally {
        leave();
      }
    },

    sessionCollect(handle) {
      enter();
      try {
        const status = exports.ts_js_collect(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'garbage collection failed' });
        }
        const info = infoWords();
        return {
          beforeBytes: info[0],
          afterBytes: info[1],
          liveHandles: info[2],
        };
      } finally {
        leave();
      }
    },

    sessionReadResultCBOR(handle) {
      enter();
      try {
        const status = exports.ts_js_read_result_cbor(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'failed to read result as CBOR' });
        }
        return readOutputCopy();
      } finally {
        leave();
      }
    },

    sessionReadException(handle) {
      enter();
      try {
        const status = exports.ts_js_read_exception(handle);
        if (status !== STATUS_CODE.OK) {
          const name = statusName(status);
          throw new TinyscriptError({ kind: name, status: name, reason: 'no uncaught exception to read' });
        }
        const info = infoWords();
        return {
          name: info[1] > 0 ? utf8Decoder.decode(readOutputSlice(info[0], info[1])) : '',
          message: info[3] > 0 ? utf8Decoder.decode(readOutputSlice(info[2], info[3])) : '',
          file: info[5] > 0 ? utf8Decoder.decode(readOutputSlice(info[4], info[5])) : '',
          line: info[6],
          column: info[7],
        };
      } finally {
        leave();
      }
    },

    sessionReadSettled(handle) {
      enter();
      try {
        const statusCode = exports.ts_js_read_settled(handle);
        if (statusCode !== STATUS_CODE.OK && statusCode !== STATUS_CODE.UNSUPPORTED) {
          const name = statusName(statusCode);
          throw new TinyscriptError({ kind: name, status: name, reason: 'result is not a promise' });
        }
        const info = infoWords();
        const kind = info[1];
        const reasonName = info[3] > 0 ? utf8Decoder.decode(readOutputSlice(info[2], info[3])) : '';
        const reasonMessage = info[5] > 0 ? utf8Decoder.decode(readOutputSlice(info[4], info[5])) : '';
        let text = null;
        let bytes = null;
        if (statusCode === STATUS_CODE.OK) {
          if (kind === 4) {
            text = info[7] > 0 ? utf8Decoder.decode(readOutputSlice(info[6], info[7])) : '';
          } else if (kind === 5 || kind === 6) {
            bytes = u8Slice.call(readOutputSlice(info[6], info[7]), 0);
          }
        }
        return {
          statusCode,
          stateCode: info[0],
          kind,
          number: exports.ts_js_number(),
          text,
          bytes,
          reasonName,
          reasonMessage,
        };
      } finally {
        leave();
      }
    },
  };
}

export async function loadWASMDriver(source) {
  const module = await compileModule(source, bundledFullURL);
  return createWASMDriver(module);
}

export async function loadWASMRuntimeDriver(source) {
  const module = await compileModule(source, bundledRuntimeURL);
  return createWASMDriver(module);
}
