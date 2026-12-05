// The terminal's bridge (slice 11 §4, decision "Slice 11, P8"): the only way between the sandbox, where the app's
// terminal code and the plugins run, and the trusted launcher outside it. The launcher sends input, resizes and the
// relayed bytes of the Chord link; the sandbox sends frames for the terminal, opens and feeds link sockets through the
// launcher, asks for plugin scripts and the server's base hash, and asks for actions on the machine (copy, open a URL,
// attach a file the user names), which the launcher confirms with the user. Messages are plain data, framed over the
// sandbox's pipes (`src/node/tui/pipe.ts`); requests carry an id their reply has.
/** The global the sandbox's bootstrap leaves the bridge on, for the base bundle's runtime to take. */
export const BRIDGE = "chordBridge";
//# sourceMappingURL=bridge.js.map