// The generated quote outlives the dynamic factory call that created it. Both factories share
// compiled code but retain distinct captured rates; every invocation must enter real WASM.
function loadRate(rate) {
    return new Function('rate', 'return function quote(price) { return price * rate; }')(rate);
}

export function main() {
    const retail = loadRate(3);
    const wholesale = loadRate(2);
    return retail(11) + wholesale(5);
}
