/**
 * Everything both entry points share. Import from `@tinyactors/scxmljs`
 * (sandboxed) or `@tinyactors/scxmljs/trusted` instead of this file.
 */
export { bind, connect } from "./bridge.js";
export { PlaybackClock, realClock, VirtualClock } from "./clock.js";
// Data model extension point (advanced): implement `DataModel` to plug in another engine
// via `SessionOptions.datamodel`.
export { DataModelError } from "./datamodel-base.js";
export { nameMatch, parseDelay, SCXML_IOPROCESSOR, SCXML_NS } from "./events.js";
export { compile, documentOrder, isAtomic, isCompound, isDescendant, properAncestors, SCXMLParseError, SCXMLValidationError, scxmlChildren, } from "./model.js";
export { parseSCXML, SCXMLSession } from "./session.js";
export { ChildSessionEvent, DoneEvent, InvokeEvent, LogEvent, MacrostepEvent, MicrostepEvent, SCXMLErrorEvent, SendEvent, } from "./session-events.js";
//# sourceMappingURL=common.js.map