#!/usr/bin/env node
// Independent conformance harness for tinyscript host protocol v1.
// Tests either side (--side=engine or --side=host) against the normative vectors
// extracted from tinyscript/spec/host-protocol.xml.
//
// Usage:
//   node protocol/harness.mjs --side=engine --vectors=build/host-protocol-vectors.json -- ./build/protocol-engine-adapter
//   node protocol/harness.mjs --side=host   --vectors=build/host-protocol-vectors.json -- node protocol/host-adapter.mjs

import { spawn } from "node:child_process";
import fs from "node:fs";
import readline from "node:readline";
import { bytesToHex, decodeCBOR, decodeRequestFrame, decodeV2EngineFrame, encodeCBOR, hexToBytes } from "./cbor.mjs";

function parseArgs(argv) {
  let side = null;
  let vectorsPath = null;
  let sep = argv.indexOf("--");
  if (sep === -1) throw new Error("expected '-- <adapter-command> [args...]'");
  const flags = argv.slice(0, sep);
  const cmd = argv.slice(sep + 1);
  if (cmd.length === 0) throw new Error("missing adapter command after '--'");
  for (const flag of flags) {
    if (flag.startsWith("--side=")) side = flag.slice("--side=".length);
    else if (flag.startsWith("--vectors=")) vectorsPath = flag.slice("--vectors=".length);
    else throw new Error(`unknown option: ${flag}`);
  }
  if (side !== "engine" && side !== "host") throw new Error("--side must be 'engine' or 'host'");
  if (!vectorsPath) throw new Error("--vectors=<path> is required");
  return { side, vectorsPath, cmd };
}

class AdapterClient {
  constructor(cmd) {
    this.proc = spawn(cmd[0], cmd.slice(1), { stdio: ["pipe", "pipe", "inherit"] });
    this.rl = readline.createInterface({ input: this.proc.stdout, crlfDelay: Infinity });
    this.waiters = [];
    this.lines = [];
    this.closed = false;
    this.rl.on("line", (line) => {
      if (this.waiters.length > 0) this.waiters.shift().resolve(line);
      else this.lines.push(line);
    });
    this.proc.on("exit", (code) => {
      this.closed = true;
      while (this.waiters.length > 0) {
        this.waiters.shift().reject(new Error(`adapter exited unexpectedly (code ${code})`));
      }
    });
  }

  async send(obj) {
    if (this.closed) throw new Error("adapter is closed");
    this.proc.stdin.write(`${JSON.stringify(obj)}\n`);
    let line;
    if (this.lines.length > 0) {
      line = this.lines.shift();
    } else {
      line = await new Promise((resolve, reject) => {
        this.waiters.push({ resolve, reject });
      });
    }
    const reply = JSON.parse(line);
    // An engine adapter reports a call the protocol's transition table does not allow.
    if (reply.violation) throw new Error(`protocol violation after ${obj.op}: ${reply.violation}`);
    return reply;
  }

  close() {
    this.proc.stdin.end();
    this.proc.kill();
  }
}

function assertEqual(actual, expected, context) {
  if (actual !== expected) {
    throw new Error(`${context}: expected ${JSON.stringify(expected)}, got ${JSON.stringify(actual)}`);
  }
}

function verifyHostReplyRule(replyHex, expectedRequestID, rule, version) {
  const replyTag = version >= 2 ? 2 : 1;
  const thrownTag = version >= 2 ? 3 : 2;
  const allowBytes = version >= 2;
  const bytes = hexToBytes(replyHex);
  const frame = decodeCBOR(bytes, { allowBytes });
  if (!Array.isArray(frame) || frame.length !== 3) {
    throw new Error(`reply must be a 3-element CBOR array, got ${JSON.stringify(frame)}`);
  }
  const [tag, requestID, payload] = frame;
  assertEqual(Number(requestID), expectedRequestID, "reply request ID");
  if (rule === "clock-ms") {
    assertEqual(tag, replyTag, "clock.now reply tag");
    if (typeof payload !== "number" || !Number.isInteger(payload) || payload < -8640000000000000 || payload > 8640000000000000) {
      throw new Error(`clock.now reply out of ECMAScript Date integer range: ${payload}`);
    }
    return;
  }
  if (rule === "random-unit") {
    assertEqual(tag, replyTag, "random.next reply tag");
    if (typeof payload !== "number" || !(payload >= 0 && payload < 1)) {
      throw new Error(`random.next reply must be in [0, 1), got ${payload}`);
    }
    return;
  }
  if (rule === "thrown-error" || rule === "dom-exception") {
    assertEqual(tag, thrownTag, "thrown reply tag");
    if (!payload || typeof payload !== "object" || Array.isArray(payload)) {
      throw new Error("thrown-error reply payload must be a map");
    }
    if (typeof payload.name !== "string" || payload.name.length === 0) {
      throw new Error("thrown-error map must have non-empty string 'name'");
    }
    if (typeof payload.message !== "string") {
      throw new Error("thrown-error map must have string 'message'");
    }
    return;
  }
  throw new Error(`unknown resultRule: ${rule}`);
}

async function runHostSuite(vectors, client) {
  const version = vectors.version || 1;
  const allowBytes = version >= 2;
  let passed = 0;
  for (const vector of vectors.host) {
    const res = await client.send({ op: "handle", requestHex: vector.requestHex });
    assertEqual(Boolean(res.accepted), vector.expect.accept, `[${vector.id}] accepted`);
    if (vector.expect.accept) {
      if (vector.expect.noReply) {
        if (res.replyHex !== undefined && res.replyHex !== null) {
          throw new Error(`[${vector.id}] notification must not emit a reply, got ${res.replyHex}`);
        }
      } else {
        if (typeof res.replyHex !== "string") {
          throw new Error(`[${vector.id}] accepted host reply missing replyHex`);
        }
        // Every accepted host reply must be valid strict minimal CBOR.
        decodeCBOR(hexToBytes(res.replyHex), { allowBytes });
        if (vector.expect.replyHex !== undefined) {
          assertEqual(res.replyHex, vector.expect.replyHex, `[${vector.id}] replyHex`);
        }
        if (vector.expect.resultRule !== undefined) {
          verifyHostReplyRule(res.replyHex, vector.expect.requestID, vector.expect.resultRule, version);
        }
      }
    }
    passed += 1;
  }
  console.log(`host protocol v${version} conformance (host side): ${passed}/${vectors.host.length} vectors passed`);
}

async function runEngineSuite(vectors, client) {
  const version = vectors.version || 1;
  let passed = 0;
  for (const vector of vectors.engine) {
    const started = await client.send({
      op: "start",
      script: vector.script,
      hostBuffers: vector.hostBuffers,
      protocol: version,
    });
    if (!started.ok) {
      throw new Error(`[${vector.id}] start failed: ${started.error || JSON.stringify(started)}`);
    }

    let finishedTurn = false;
    for (let i = 0; i < vector.steps.length; i += 1) {
      const step = vector.steps[i];
      const kind = step.kind || "request";
      if (kind === "request") {
        const runRes = await client.send({ op: "run", fuel: 10_000_000 });
        assertEqual(runRes.status, "EFFECT", `[${vector.id} step ${i + 1}] status`);
        assertEqual(runRes.messageHex, step.expectRequest.hex, `[${vector.id} step ${i + 1}] request hex`);
        const decodedReq = version >= 2
          ? decodeV2EngineFrame(hexToBytes(runRes.messageHex))
          : decodeRequestFrame(hexToBytes(runRes.messageHex));
        assertEqual(Number(decodedReq.requestID), step.expectRequest.requestID, `[${vector.id} step ${i + 1}] wire requestID`);
        if (version >= 2) {
          assertEqual(Number(runRes.requestID), step.expectRequest.requestID, `[${vector.id} step ${i + 1}] outcome.request`);
        }

        for (const bad of step.rejectReplies) {
          const rej = await client.send({ op: "reply", replyHex: bad.hex });
          if (rej.status === "OK") {
            throw new Error(`[${vector.id} step ${i + 1}] expected rejection for (${bad.reason}), got OK`);
          }
          // Confirm the pending EFFECT was NOT consumed.
          const still = await client.send({ op: "run", fuel: 5 });
          assertEqual(still.status, "EFFECT", `[${vector.id} step ${i + 1}] pending after (${bad.reason})`);
          assertEqual(still.instructions, 0, `[${vector.id} step ${i + 1}] zero fuel while pending`);
          assertEqual(still.messageHex, step.expectRequest.hex, `[${vector.id} step ${i + 1}] unchanged messageHex`);
        }

        const okReply = await client.send({ op: "reply", replyHex: step.sendReply.hex });
        assertEqual(okReply.status, "OK", `[${vector.id} step ${i + 1}] accept valid reply`);
      } else if (kind === "notification") {
        const runRes = await client.send({ op: "run", fuel: 10_000_000 });
        assertEqual(runRes.status, "NOTIFY", `[${vector.id} step ${i + 1}] status`);
        assertEqual(runRes.messageHex, step.expectNotification.hex, `[${vector.id} step ${i + 1}] notification hex`);
        assertEqual(Number(runRes.requestID || 0), 0, `[${vector.id} step ${i + 1}] notification outcome.request`);
        decodeV2EngineFrame(hexToBytes(runRes.messageHex));
        for (const bad of step.rejectReplies || []) {
          const rej = await client.send({ op: "reply", replyHex: bad.hex });
          if (rej.status === "OK") {
            throw new Error(`[${vector.id} step ${i + 1}] notification must refuse reply (${bad.reason})`);
          }
        }
      } else if (kind === "async-request") {
        const runRes = await client.send({ op: "run", fuel: 10_000_000 });
        assertEqual(runRes.status, "NOTIFY", `[${vector.id} step ${i + 1}] async emit status`);
        assertEqual(runRes.messageHex, step.expectAsyncRequest.hex, `[${vector.id} step ${i + 1}] async request hex`);
        const decodedReq = decodeV2EngineFrame(hexToBytes(runRes.messageHex));
        assertEqual(decodedReq.kind, 1, `[${vector.id} step ${i + 1}] async request kind`);
        assertEqual(Number(decodedReq.requestID), step.expectAsyncRequest.requestID, `[${vector.id} step ${i + 1}] wire requestID`);
        assertEqual(Number(runRes.requestID), step.expectAsyncRequest.requestID, `[${vector.id} step ${i + 1}] outcome.request`);
      } else if (kind === "deliver-reply") {
        if (!finishedTurn) {
          const doneTurn = await client.send({ op: "run", fuel: 10_000_000 });
          assertEqual(doneTurn.status, "DONE", `[${vector.id} step ${i + 1}] finish turn before async reply`);
          finishedTurn = true;
        }
        const okReply = await client.send({ op: "reply", replyHex: step.deliverReply.hex });
        assertEqual(okReply.status, "OK", `[${vector.id} step ${i + 1}] deliver async reply`);
        if (step.runJobs) {
          const startedJobs = await client.send({ op: "startJobs" });
          if (startedJobs.status === "OK") {
            // Next step (or final run) drives ta_tinyscript_run for the queued jobs.
            const nextStep = vector.steps[i + 1];
            if (!nextStep || nextStep.kind === "deliver-reply") {
              const drained = await client.send({ op: "run", fuel: 10_000_000 });
              assertEqual(drained.status, "DONE", `[${vector.id} step ${i + 1}] drain jobs to DONE`);
            }
          } else {
            assertEqual(startedJobs.status, "DONE", `[${vector.id} step ${i + 1}] startJobs status`);
          }
        }
      } else if (kind === "run") {
        const res = await client.send({ op: "run", fuel: 10_000_000 });
        assertEqual(res.status, step.expect, `[${vector.id} step ${i + 1}] run status`);
        if (step.hex !== undefined) {
          assertEqual(res.messageHex, step.hex, `[${vector.id} step ${i + 1}] message hex`);
          decodeV2EngineFrame(hexToBytes(res.messageHex));
        }
        if (step.requestID !== undefined) {
          assertEqual(Number(res.requestID || 0), step.requestID, `[${vector.id} step ${i + 1}] outcome.request`);
        }
        if (step.result !== undefined) assertEqual(res.result, step.result, `[${vector.id} step ${i + 1}] result`);
      } else if (kind === "reply") {
        const res = await client.send({ op: "reply", replyHex: step.hex });
        assertEqual(res.status, step.expect, `[${vector.id} step ${i + 1}] reply (${step.reason || "accepted"})`);
      } else if (kind === "start-jobs") {
        const res = await client.send({ op: "startJobs" });
        assertEqual(res.status, step.expect, `[${vector.id} step ${i + 1}] startJobs`);
      } else if (kind === "collect" || kind === "park") {
        const res = await client.send({ op: kind });
        assertEqual(res.status, "OK", `[${vector.id} step ${i + 1}] ${kind}`);
      } else if (kind === "async-requests") {
        for (let n = 0; n < step.count; n += 1) {
          const id = step.firstID + n;
          const res = await client.send({ op: "run", fuel: 10_000_000 });
          assertEqual(res.status, "NOTIFY", `[${vector.id} step ${i + 1}] async request ${id} status`);
          const frame = decodeV2EngineFrame(hexToBytes(res.messageHex));
          assertEqual(frame.kind, 1, `[${vector.id} step ${i + 1}] async request ${id} kind`);
          assertEqual(Number(frame.requestID), id, `[${vector.id} step ${i + 1}] async request ${id} wire id`);
          assertEqual(Number(res.requestID), id, `[${vector.id} step ${i + 1}] async request ${id} outcome.request`);
          assertEqual(frame.method, step.method, `[${vector.id} step ${i + 1}] async request ${id} method`);
          assertEqual(JSON.stringify(frame.args), JSON.stringify([id]), `[${vector.id} step ${i + 1}] async request ${id} args`);
        }
      } else if (kind === "replies") {
        const ids = Array.from({ length: step.count }, (_, n) => step.firstID + n);
        const order = step.order === "descending" ? ids.reverse()
          : step.order === "odd-even" ? [...ids.filter((id) => id % 2 === 1), ...ids.filter((id) => id % 2 === 0)]
          : ids;
        for (const id of order) {
          const res = await client.send({ op: "reply", replyHex: bytesToHex(encodeCBOR([2, id, id])) });
          assertEqual(res.status, "OK", `[${vector.id} step ${i + 1}] reply to ${id}`);
        }
      } else {
        throw new Error(`unknown step kind: ${kind}`);
      }
    }

    const finalRes = await client.send({ op: "run", fuel: 10_000_000 });
    assertEqual(finalRes.status, vector.expectOutcome.status, `[${vector.id}] final status`);
    if (vector.expectOutcome.result !== undefined) {
      assertEqual(finalRes.result, vector.expectOutcome.result, `[${vector.id}] final result`);
    }
    passed += 1;
  }

  let bufferPassed = 0;
  for (const check of vectors.bufferChecks) {
    const res = await client.send({ op: "bufferCheck", id: check.id, protocol: version });
    assertEqual(res.status, check.expect, `[buffer-check ${check.id}] status`);
    bufferPassed += 1;
  }

  console.log(
    `host protocol v${version} conformance (engine side): ${passed}/${vectors.engine.length} vectors, ${bufferPassed}/${vectors.bufferChecks.length} buffer checks passed`,
  );
}

async function main() {
  const { side, vectorsPath, cmd } = parseArgs(process.argv.slice(2));
  const vectors = JSON.parse(fs.readFileSync(vectorsPath, "utf8"));
  const client = new AdapterClient(cmd);
  try {
    if (side === "host") await runHostSuite(vectors, client);
    else await runEngineSuite(vectors, client);
  } finally {
    client.close();
  }
}

main().catch((error) => {
  console.error(error.stack || error.message);
  process.exit(1);
});
