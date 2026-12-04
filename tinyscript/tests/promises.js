// Promises and their jobs (tests/cli.sh compares the lines): the jobs run after main returns, in
// the order they were queued, so each line says when it ran.

class Order {
    constructor(id, total) { this.id = id; this.total = total; }
}

function charge(order) {
    return new Promise((resolve, reject) => {
        if (order.total > 100) reject(new RangeError("limit exceeded for " + order.id));
        else resolve({ id: order.id, charged: order.total });
    });
}

function later(fn) { Promise.resolve().then(fn); }

export function main() {
    console.log("start");
    charge(new Order("a-1", 40)).then(receipt => console.log("charged " + receipt.id + " " + receipt.charged));
    charge(new Order("a-2", 400)).catch(error => console.log("declined " + error.name + ": " + error.message));
    Promise.resolve(1).then(n => n + 1).then(n => { console.log("chained " + n); return { then(ok) { ok(n * 10); } }; })
        .then(n => console.log("thenable " + n));
    const settled = Promise.reject(new Error("refund failed")).finally(() => console.log("finally runs"));
    settled.then(() => console.log("not reached"), error => console.log("still rejected: " + error.message));
    Promise.all([1, Promise.resolve(2), { then(ok) { ok(3); } }]).then(values => console.log("all " + values.join(",")));
    Promise.allSettled([Promise.reject("x"), 2]).then(results =>
        console.log("allSettled " + results.map(r => r.status + ":" + (r.status === "fulfilled" ? r.value : r.reason)).join(",")));
    Promise.any([Promise.reject("a"), Promise.reject("b")]).catch(error =>
        console.log("any " + (error instanceof AggregateError) + " " + error.errors.join(",")));
    Promise.race([new Promise(() => {}), Promise.resolve("first")]).then(v => console.log("race " + v));
    const resolvers = Promise.withResolvers();
    resolvers.promise.then(v => console.log("withResolvers " + v));
    resolvers.resolve("later");
    Promise.try((a, b) => a + b, 2, 3).then(v => console.log("try " + v));
    const self = new Promise(r => later(() => r(self)));
    self.catch(error => console.log("self " + (error instanceof TypeError)));
    const p = Promise.resolve(7);
    console.log("identity " + (Promise.resolve(p) === p) + " " + Object.prototype.toString.call(p));
    class Tracked extends Promise {}
    const tracked = Tracked.resolve(5).then(v => v);
    console.log("subclass " + (tracked instanceof Tracked) + " " + (Promise[Symbol.species] === Promise));
    try { Promise(() => {}); } catch (error) { console.log("call " + (error instanceof TypeError)); }
    console.log("end");
    return 0;
}
