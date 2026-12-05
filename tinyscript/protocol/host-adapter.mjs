#!/usr/bin/env node
// Reference host adapter for tinyscript host protocol conformance tests (v1 and --v2).
// Reads JSON lines {"op":"handle","requestHex":"..."} on stdin and writes
// {"accepted":true,"replyHex":"..."} / {"accepted":true,"noReply":true} or
// {"accepted":false,"reason":"..."} on stdout.

import readline from "node:readline";
import { bytesToHex, decodeRequestFrame, decodeV2EngineFrame, encodeCBOR, hexToBytes } from "./cbor.mjs";

const V2 = process.argv.includes("--v2");

function handleV1(requestHex) {
  let req;
  try {
    req = decodeRequestFrame(hexToBytes(requestHex));
  } catch (error) {
    return { accepted: false, reason: error.message };
  }

  const { requestID, method, args } = req;
  if (method === "clock.now") {
    if (args.length !== 0) return { accepted: false, reason: "clock.now takes no arguments" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([1, requestID, 1700000000000])) };
  }
  if (method === "random.next") {
    if (args.length !== 0) return { accepted: false, reason: "random.next takes no arguments" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([1, requestID, 0.5])) };
  }
  if (method === "console.write") {
    if (args.length !== 1) return { accepted: false, reason: "console.write takes 1 argument" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([1, requestID, null])) };
  }
  if (method === "echo") {
    if (args.length !== 1) return { accepted: false, reason: "echo takes 1 argument" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([1, requestID, args[0]])) };
  }
  return {
    accepted: true,
    replyHex: bytesToHex(encodeCBOR([2, requestID, { name: "Error", message: `unauthorized method: ${method}` }])),
  };
}

function handleV2(requestHex) {
  let frame;
  try {
    frame = decodeV2EngineFrame(hexToBytes(requestHex));
  } catch (error) {
    return { accepted: false, reason: error.message };
  }

  const { kind, requestID, method, args } = frame;
  if (kind === 4) {
    if (method === "console.write") {
      if (args.length !== 1) return { accepted: false, reason: "console.write takes 1 argument" };
      return { accepted: true, noReply: true };
    }
    if (method === "timer.cancel" || method === "request.cancel") {
      if (args.length !== 1) return { accepted: false, reason: `${method} takes 1 argument` };
      return { accepted: true, noReply: true };
    }
    return { accepted: false, reason: `unknown notification method: ${method}` };
  }

  if (method === "clock.now") {
    if (kind !== 0) return { accepted: false, reason: "clock.now must be a sync request (kind 0)" };
    if (args.length !== 0) return { accepted: false, reason: "clock.now takes no arguments" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([2, requestID, 1700000000000])) };
  }
  if (method === "random.next") {
    if (kind !== 0) return { accepted: false, reason: "random.next must be a sync request (kind 0)" };
    if (args.length !== 0) return { accepted: false, reason: "random.next takes no arguments" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([2, requestID, 0.5])) };
  }
  if (method === "echo") {
    if (args.length !== 1) return { accepted: false, reason: "echo takes 1 argument" };
    return { accepted: true, replyHex: bytesToHex(encodeCBOR([2, requestID, args[0]])) };
  }
  return {
    accepted: true,
    replyHex: bytesToHex(encodeCBOR([3, requestID, { name: "Error", message: `unauthorized method: ${method}` }])),
  };
}

const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
rl.on("line", (line) => {
  if (!line.trim()) return;
  const msg = JSON.parse(line);
  if (msg.op === "handle") {
    process.stdout.write(`${JSON.stringify(V2 ? handleV2(msg.requestHex) : handleV1(msg.requestHex))}\n`);
  } else {
    process.stdout.write(`${JSON.stringify({ accepted: false, reason: `unknown op: ${msg.op}` })}\n`);
  }
});
