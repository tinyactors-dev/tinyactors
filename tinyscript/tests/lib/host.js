// tinyscript:host as a transcript program sees it. The replay drivers map
// "tinyscript:host" here; this module alone reaches the engine's own.
// Tinyscript's host replies carry a value and cannot throw, so a replayed
// reply is an envelope: [0, value] returns the value, [1, error] throws it,
// made an Error of the class its name gives when it is a map.
import {request as exchange} from "tinyscript:host";

const classes = {
    Error: Error, TypeError: TypeError, RangeError: RangeError,
    SyntaxError: SyntaxError, ReferenceError: ReferenceError,
};

function thrown(data) {
    if (data === null || typeof data !== "object" || Array.isArray(data)) return data;
    const name = typeof data.name === "string" ? data.name : "Error";
    const make = Object.hasOwn(classes, name) ? classes[name] : Error;
    const error = new make(typeof data.message === "string" ? data.message : "");
    for (const key of Object.keys(data))
        if (key !== "message") error[key] = data[key];
    return error;
}

export function request(method, args) {
    const reply = exchange(method, args);
    if (reply[0] === 0) return reply[1];
    throw thrown(reply[1]);
}
