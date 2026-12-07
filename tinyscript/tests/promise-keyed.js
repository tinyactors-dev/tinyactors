// Promise.allKeyed and Promise.allSettledKeyed (Await Dictionary): an order's parts fetched by
// name, settled as one object of the same names. Each line is printed once its promise settles.

function fetchPart(name, ms) {
    return new Promise((resolve, reject) => {
        if (ms < 0) reject(new Error(name + " unavailable"));
        else resolve(name + "@" + ms);
    });
}

export async function main() {
    const order = { customer: fetchPart("customer", 1), items: fetchPart("items", 2), total: 42 };
    Object.defineProperty(order, "hidden", { value: fetchPart("hidden", 3), enumerable: false });
    const parts = await Promise.allKeyed(order);
    console.log("keys " + Object.keys(parts).join(","));
    console.log("values " + parts.customer + " " + parts.items + " " + parts.total);
    console.log("prototype " + Object.getPrototypeOf(parts));
    const settled = await Promise.allSettledKeyed({ payment: fetchPart("payment", -1), invoice: fetchPart("invoice", 4) });
    console.log("payment " + settled.payment.status + " " + settled.payment.reason.message);
    console.log("invoice " + settled.invoice.status + " " + settled.invoice.value);
    try { await Promise.allKeyed({ refund: fetchPart("refund", -1), receipt: 1 }); }
    catch (error) { console.log("rejected " + error.message); }
    try { await Promise.allKeyed([1]).then(r => console.log("array " + r[0])); await Promise.allKeyed(5); }
    catch (error) { console.log("primitive " + (error instanceof TypeError)); }
    const empty = await Promise.allKeyed({});
    console.log("empty " + Object.keys(empty).length + " " + Promise.allKeyed.length + " " + Promise.allSettledKeyed.name);
    return 0;
}
