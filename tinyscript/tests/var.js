function parameter(x) {
    var x;
    if (x !== 2) return 1;
    var x = 'ab';
    return x === 'ab' ? 0 : 2;
}
function outer() {
    var id = 14;
    const factory = () => {
        const get = () => id;
        if (get() !== undefined) return 1;
        var id = 19;
        return get() === 19 ? 0 : 2;
    };
    return factory() + (id === 14 ? 0 : 3);
}
function sameFunction() {
    var f;
    if (f() !== 1) return 1;
    function f(){ return 1; }
    var f = () => 2;
    return f() === 2 ? 0 : 1;
}
export function main() {
    let later;
    if (later !== undefined) return 9;
    later = "value";
    if (later !== "value" || sameFunction()) return 10;
    if (x !== undefined) return 1;
    if (false) { var x = 33; }
    var a = x, b = 2, c;
    if (a !== undefined || c !== undefined) return 2;
    var b;
    b += 3;
    if (b !== 5) return 3;
    const callbacks=[];
    for (var i=0;i<3;i++) callbacks.push(()=>i);
    if (i !== 3 || callbacks[0]() !== 3 || callbacks[2]() !== 3) return 4;
    for (var item of [1n,'done']) callbacks.push(()=>item);
    if (item !== 'done' || callbacks[3]() !== 'done') return 5;
    { let x = 4; if (x !== 4) return 6; }
    if (x !== undefined || parameter(2) || outer()) return 7;
    const data={var:31};
    return data.var === 31 ? 0 : 8;
}
