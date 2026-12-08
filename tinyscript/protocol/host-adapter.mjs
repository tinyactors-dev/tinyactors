#!/usr/bin/env node
// Reference host adapter for tinyscript host protocol conformance tests.
// Reads JSON lines {"op":"handle","requestHex":"..."} on stdin and writes
// {"accepted":true,"replyHex":"..."} / {"accepted":true,"noReply":true} or
// {"accepted":false,"reason":"..."} on stdout.

import readline from "node:readline";
import { bytesToHex, decodeV2EngineFrame, encodeCBOR, hexToBytes } from "./cbor.mjs";
import { KIND, methods } from "./generated.mjs";

// The host's own notifications beside the built-in ones; any other is refused.
const HOST_NOTIFICATIONS = new Set(["timer.cancel", "request.cancel"]);

function handle(requestHex) {
  let frame;
  try {
    frame = decodeV2EngineFrame(hexToBytes(requestHex));
  } catch (error) {
    return { accepted: false, reason: error.message };
  }

  const { kind, requestID, method, args } = frame;
  // A built-in method is sent in its frame kind with its argument count (generated.mjs).
  const builtIn = methods.find((candidate) => candidate.wire === method);
  if (builtIn) {
    if (kind !== builtIn.kind) return { accepted: false, reason: `${method} is sent in frame kind ${builtIn.kind}` };
    if (args.length < builtIn.argumentsMin || args.length > builtIn.argumentsMax) {
      return { accepted: false, reason: `${method} takes ${builtIn.argumentsMin} to ${builtIn.argumentsMax} arguments` };
    }
  }
  if (kind === KIND.NOTIFICATION) {
    if (builtIn || HOST_NOTIFICATIONS.has(method)) {
      if (!builtIn && args.length !== 1) return { accepted: false, reason: `${method} takes 1 argument` };
      return { accepted: true, noReply: true };
    }
    return { accepted: false, reason: `unknown notification method: ${method}` };
  }
  if (method === "clock.now") return { accepted: true, replyHex: bytesToHex(encodeCBOR([KIND.REPLY, requestID, 1700000000000])) };
  if (method === "random.next") return { accepted: true, replyHex: bytesToHex(encodeCBOR([KIND.REPLY, requestID, 0.5])) };
  if (method === "echo") {
    if (args.length !== 1) return { accepted: false, reason: "echo takes 1 argument" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([KIND.REPLY, requestID, args[0]])) };
  }
  return {
    accepted: true,
    replyHex: bytesToHex(encodeCBOR([KIND.THROWN_REPLY, requestID, { name: "Error", message: `unauthorized method: ${method}` }])),
  };
}

const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
rl.on("line", (line) => {
  if (!line.trim()) return;
  const msg = JSON.parse(line);
  if (msg.op === "handle") {
    process.stdout.write(`${JSON.stringify(handle(msg.requestHex))}\n`);
  } else {
    process.stdout.write(`${JSON.stringify({ accepted: false, reason: `unknown op: ${msg.op}` })}\n`);
  }
});
