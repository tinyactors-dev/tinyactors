function validate(record, initial) {
    if (Object.getPrototypeOf(record) !== Object.prototype || String(Object.keys(record)) !== "value,done") return false;
    const desc = Object.getOwnPropertyDescriptor(record, "done");
    if (!desc.writable || !desc.configurable || !desc.enumerable || desc.value!==false || record.value!==initial) return false;
    record.value = {visible: 10};
    Object.defineProperty(record,"done",{value:"later",writable:false});
    if (record.done!=="later" || Reflect.set(record,"done",true)!==false || !Reflect.deleteProperty(record,"value")) return false;
    Object.setPrototypeOf(record,{value:15});
    const add = function (n) { return this.value + n; }.bind(record,27);
    if (add()!==42 || Object.hasOwn(record,"value")) return false;
    Object.freeze(record);
    return Object.isFrozen(record) && !Reflect.deleteProperty(record,"done") && !Reflect.set(record,"added",4);
}
export function main() {
    const arr = [19];
    if (!validate(arr.values().next(),19)) return 1;
    const s = new Set([29]);
    const it = s.values();
    if (!validate(it.next(),29)) return 2;
    const exhausted = it.next();
    if (exhausted.value!==undefined || exhausted.done!==true || exhausted===it.next()) return 3;
    exhausted.done="yes";
    if (exhausted.done!=="yes" || it.next().done!==true) return 4;
    const records = new Map([[1,2]]);
    if (!validate(records.values().next(),2)) return 5;
    return 0;
}
