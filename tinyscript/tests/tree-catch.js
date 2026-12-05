// catch binds its parameter through the patterns' binding, or binds nothing.
function named(x) { try { throw x; } catch (e) { return e + 1; } }
function none() { try { throw 1; } catch { return 2; } }
function nested(x) { try { try { throw x; } catch (e) { throw e * 2; } } catch (f) { return f; } }
export function main() {
    if (named(3) !== 4) return 1;
    if (none() !== 2) return 2;
    if (nested(5) !== 10) return 3;
    return 0;
}
