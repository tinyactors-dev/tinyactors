/**
 * Every user-visible string of `<scxml-view>`, with English defaults.
 *
 * Hosts translate by setting a partial override:
 *
 *   view.strings = { expand: "Aufklappen", statesInside: (n) => `${n} Zustände` };
 *
 * Keys that interpolate values or counts are functions, so a translation
 * controls word order and plural forms.
 */
const plural = new Intl.PluralRules("en");
/** The English defaults of `ViewStrings`; unset keys of `view.strings` fall back to these. */
export const defaultViewStrings = {
    diagramLabel: (chart) => `Statechart ${chart}`,
    stateLabel: (name, kind, active, reached) => `${name}, ${kind}${active ? ", active" : reached ? ", reached" : ""}`,
    kinds: {
        atomic: "state",
        compound: "compound state",
        parallel: "parallel state",
        final: "final state",
        history: "history",
    },
    transitionLabel: (events, targets) => `${events}${targets ? ` → ${targets}` : ""}`,
    transitionInactive: "Not accepted in the current state",
    eventless: "ε",
    moreInternal: (n) => `+${n} more`,
    statesInside: (n) => `${n} ${plural.select(n) === "one" ? "state" : "states"}`,
    expand: "Expand",
    collapse: "Collapse",
    helpLabel: (name) => `About ${name}`,
    noDescription: "No description: document a state with an XML comment right before it, or set the view's descriptions property.",
    helpTransitions: "Transitions",
    standInsLabel: "Sent",
    received: (n) => (n === 1 ? "1 message received" : `${n} messages received`),
    variablesLabel: "Variables",
    runLabel: "Run the chart",
    restart: "Restart (a fresh session)",
    hintWheel: (key) => `${key} + scroll to zoom`,
    hintTouch: "Use two fingers to move the diagram",
    goTo: (state) => `Go to ${state}`,
    formLabel: (event) => `Data for ${event}`,
    formSend: "Send",
    formCancel: "Cancel",
    takesData: "takes data",
    condition: "Condition",
    zoomIn: "Zoom in (+)",
    zoomOut: "Zoom out (−)",
    zoomReset: "Fit to width (0)",
    zoomLevel: (p) => `${p}%`,
    fit: "Fit",
    zoomActual: "Actual size (100%)",
    zoomToolbar: "Zoom (also Ctrl or ⌘ + scroll wheel, pinch, double tap, or + and −; drag to pan)",
    foldedNotice: (hidden, groups) => `Large chart: ${hidden} ${plural.select(hidden) === "one" ? "state is" : "states are"} folded into ${groups} ${plural.select(groups) === "one" ? "group" : "groups"}. Expand a group to see inside, or explore the chart level by level with <scxml-explorer>.`,
    expandAll: "Expand all",
    loading: "Loading chart…",
    noSource: 'No SCXML to show: set the src attribute, add an inline <script type="application/scxml+xml">, or set the session property.',
    errorTitle: "This chart can't be shown",
    terminated: "The machine has terminated.",
    warningsSummary: (n) => `⚠ ${n} ${plural.select(n) === "one" ? "warning" : "warnings"} about this chart`,
    showWarningState: "Show the state",
    playbackLabel: "Playback",
    play: "Play",
    pause: "Pause",
    playKey: "Space",
    stepHint: "Step: run until the next step (.)",
    speedLabel: "Speed: click for the next one",
    speedButton: (speed) => `Speed ${speed}`,
    clockTime: (t) => `t = ${t}`,
    announceStep: (event, entered) => `${event ?? "Started"}: ${entered.length ? `now in ${entered.join(", ")}` : "no change"}`,
    announceSent: (name) => `Sent ${name}`,
    sentNothing: (name) => `${name} changed nothing: no active state takes it right now, or its condition was false.`,
    sentError: (name, message) => `${name} raised an error, so nothing changed: ${message}`,
};
//# sourceMappingURL=strings.js.map