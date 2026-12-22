// A generated generator keeps its defining instance across next, throw and return; its finally
// can suspend while a return completion is pending.
export function main() {
    const quotes = new Function('return function* quotes(cents) { try { yield cents; } catch (error) { yield error.message; } finally { yield "audited"; } return 9; }')();
    const cancelled = quotes(7);
    const first = cancelled.next();
    const audit = cancelled.return(11);
    const end = cancelled.next();
    const failed = quotes(8);
    failed.next();
    const caught = failed.throw(new Error('pricing failed'));
    const failureAudit = failed.next();
    const failureEnd = failed.next();
    return [first, audit, end, caught, failureAudit, failureEnd];
}
