// Native Node-API addon loader and driver for @tinyactors/tinyscript.
// Loads build/tinyscript.node first (in-repo development build), then the
// matching optional platform package (@tinyactors/tinyscript-<os>-<cpu>[-gnu])
// whose version must equal this package's version.
import { createRequire } from 'node:module';
import {
  STATUS_CODE,
  TinyscriptError,
  diagnosticToError,
  statusName,
} from './shared.mjs';

const require = createRequire(import.meta.url);

const PLATFORM_PACKAGES = Object.freeze({
  'darwin-arm64': '@tinyactors/tinyscript-darwin-arm64',
  'darwin-x64': '@tinyactors/tinyscript-darwin-x64',
  'linux-x64': '@tinyactors/tinyscript-linux-x64-gnu',
  'linux-arm64': '@tinyactors/tinyscript-linux-arm64-gnu',
});

function notFound(error) {
  return error?.code === 'MODULE_NOT_FOUND';
}

let cachedAddon;
let cachedError = null;

export function loadNativeAddon() {
  if (cachedAddon !== undefined) return cachedAddon;
  if (cachedError !== null) throw cachedError;

  try {
    cachedAddon = require('../build/tinyscript.node');
    return cachedAddon;
  } catch (error) {
    if (!notFound(error)) {
      cachedError = error;
      throw error;
    }
  }

  const key = `${process.platform}-${process.arch}`;
  const platformPackage = PLATFORM_PACKAGES[key];
  if (!platformPackage) {
    cachedError = new Error(
      `@tinyactors/tinyscript/node: no native addon for ${key} ` +
        '(prebuilt addons cover darwin-arm64, darwin-x64, linux-x64, and linux-arm64); ' +
        'use @tinyactors/tinyscript or @tinyactors/tinyscript/wasm for WebAssembly on any platform',
    );
    throw cachedError;
  }

  const { version } = require('../package.json');
  let installed;
  try {
    installed = require(`${platformPackage}/package.json`).version;
  } catch (error) {
    if (!notFound(error)) {
      cachedError = error;
      throw error;
    }
    cachedError = new Error(
      `@tinyactors/tinyscript/node: ${platformPackage} is not installed ` +
        '(an install of @tinyactors/tinyscript brings it as an optional dependency on supported platforms), ' +
        'and this is not a repository build (mise run build); ' +
        'use @tinyactors/tinyscript/wasm for WebAssembly without a native addon',
      { cause: error },
    );
    throw cachedError;
  }
  if (installed !== version) {
    cachedError = new Error(
      `@tinyactors/tinyscript/node: ${platformPackage} is ${installed}, not ${version}: reinstall @tinyactors/tinyscript`,
    );
    throw cachedError;
  }

  cachedAddon = require(platformPackage);
  return cachedAddon;
}

export function tryLoadNativeAddon() {
  try {
    return loadNativeAddon();
  } catch {
    return null;
  }
}

export function createNativeDriver(addon, { hasCompiler }) {
  const info = addon.version();
  return {
    backend: 'node',
    version: `${info.major}.${info.minor}.${info.patch}`,
    hostProtocolVersion: info.hostProtocolVersion,
    hasCompiler,

    compile(request) {
      const out = addon.compile(request);
      if (!out.ok) {
        throw diagnosticToError(out.status, 'compile', 'compilation failed', out.message, out.name, out.offset);
      }
      return out.image;
    },

    programOpen(imageCopy) {
      const out = addon.programOpen(imageCopy);
      if (!out.ok) {
        throw diagnosticToError(out.status, 'invalid', 'failed to open compiled image', out.message, out.name, out.offset);
      }
      return out.handle;
    },

    programClose(handle) {
      const status = addon.programClose(handle);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to close program' });
      }
    },

    programDisassemble(handle) {
      const out = addon.programDisassemble(handle);
      if (out.status !== STATUS_CODE.OK) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to disassemble program' });
      }
      return out.text;
    },

    engineOpen(opts) {
      const out = addon.engineOpen(opts);
      if (!out.ok) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to open engine' });
      }
      return out.handle;
    },

    engineClose(handle) {
      const status = addon.engineClose(handle);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to close engine' });
      }
    },

    sessionOpen(engineHandle, programHandle, opts) {
      const out = addon.sessionOpen(engineHandle, programHandle, opts);
      if (!out.ok) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to open session' });
      }
      return out.handle;
    },

    sessionReload(engineHandle, programHandle, opts) {
      const out = addon.sessionReload(engineHandle, programHandle, opts);
      if (!out.ok) {
        throw diagnosticToError(out.status, 'invalid', 'failed to reload session', out.message, out.name, out.offset);
      }
      return out.handle;
    },

    sessionClose(handle) {
      const status = addon.sessionClose(handle);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to close session' });
      }
    },

    sessionOffload(handle, opts) {
      const out = addon.sessionOffload(handle, opts);
      if (out.status !== STATUS_CODE.OK) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to offload session' });
      }
      return out.bytes;
    },

    sessionCall(handle, opts) {
      const status = addon.sessionCall(handle, opts);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({
          kind: name,
          status: name,
          reason: opts.exportName ? `failed to call export "${opts.exportName}"` : 'failed to call module start',
        });
      }
    },

    sessionRun(handle, fuel) {
      const step = addon.sessionRun(handle, fuel);
      return {
        statusCode: step.status,
        instructions: step.instructions,
        requestID: step.requestID,
        rawBytes: step.message,
      };
    },

    sessionReply(handle, frame) {
      const status = addon.sessionReply(handle, frame);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'reply refused by session' });
      }
    },

    sessionResume(handle, opts) {
      const status = addon.sessionResume(handle, {
        kind: opts.kindCode,
        requestID: opts.requestID,
        cbor: opts.cborBytes,
      });
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'resume refused by session' });
      }
    },

    sessionCancel(handle) {
      const status = addon.sessionCancel(handle);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'cancel failed' });
      }
    },

    sessionRunJobs(handle) {
      const status = addon.sessionRunJobs(handle);
      if (status === STATUS_CODE.OK) return true;
      if (status === STATUS_CODE.DONE) return false;
      const name = statusName(status);
      throw new TinyscriptError({ kind: name, status: name, reason: 'runJobs refused by session' });
    },

    sessionEndJob(handle) {
      const status = addon.sessionEndJob(handle);
      if (status !== STATUS_CODE.OK) {
        const name = statusName(status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'endJob refused by session' });
      }
    },

    sessionCollect(handle) {
      const out = addon.sessionCollect(handle);
      if (out.status !== STATUS_CODE.OK) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'garbage collection failed' });
      }
      return {
        beforeBytes: out.beforeBytes,
        afterBytes: out.afterBytes,
        liveHandles: out.liveHandles,
      };
    },

    sessionReadResultCBOR(handle) {
      const out = addon.sessionReadResultCBOR(handle);
      if (out.status !== STATUS_CODE.OK) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'failed to read result as CBOR' });
      }
      return out.bytes;
    },

    sessionReadException(handle) {
      const out = addon.sessionReadException(handle);
      if (out.status !== STATUS_CODE.OK) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'no uncaught exception to read' });
      }
      return {
        name: out.name,
        message: out.message,
        file: out.file,
        line: out.line,
        column: out.column,
      };
    },

    sessionReadSettled(handle) {
      const out = addon.sessionReadSettled(handle);
      if (out.status !== STATUS_CODE.OK && out.status !== STATUS_CODE.UNSUPPORTED) {
        const name = statusName(out.status);
        throw new TinyscriptError({ kind: name, status: name, reason: 'result is not a promise' });
      }
      return {
        statusCode: out.status,
        stateCode: out.state,
        kind: out.kind,
        number: out.number,
        text: out.text,
        bytes: out.bytes,
        reasonName: out.reasonName,
        reasonMessage: out.reasonMessage,
      };
    },
  };
}
