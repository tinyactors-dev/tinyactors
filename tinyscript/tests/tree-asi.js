// Automatic semicolon insertion: before a line break (a comment's included), a closing brace and
// the end of the source.
function f() {
    let a = 1
    a = a + 1 // a line comment
    a = a * 3 /* a block comment
    over two lines */ a = a + 1
    return a }
export function main() { return f() === 7 ? 0 : 1 }
