// Links for apps: the link interface adapters implement, the in-memory pair, IPC and WebSocket links, the link that tells
// who closed it, the codecs a link may use, its limits per part and the compressor a host may bring.
export { binaryCodec } from "./binary.js";
export { ipcLink } from "./ipc.js";
export { memoryLinkPair } from "./link.js";
export { TellingLink } from "./telling.js";
export { describeMessage, textCodec } from "./text.js";
export { webSocketLink } from "./websocket.js";
//# sourceMappingURL=index.js.map