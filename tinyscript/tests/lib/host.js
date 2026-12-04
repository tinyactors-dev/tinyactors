// tinyscript:host as a transcript program sees it. The replay drivers map
// "tinyscript:host" here; this module alone reaches the engine's own. A
// replayed reply that throws is a thrown reply, [2, id, error], which the
// engine's request throws itself, so nothing here unwraps it.
export {request} from "tinyscript:host";
