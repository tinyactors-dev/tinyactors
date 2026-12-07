// An order's reminders on timers: a payment reminder, a shipping notice and a cancellation window
// that is closed early. Each line says when, on the session's clock, its timer fired.
const opened = Date.now();

function note(text: string): void {
    console.log(`+${Date.now() - opened} ms ${text}`);
}

export function schedule(): number {
    setTimeout(() => note("ship order 1042"), 300);
    setTimeout((amount: number, currency: string) => note(`remind payment ${amount} ${currency}`), 100, 59, "EUR");
    const window = setTimeout(() => note("cancellation window closed"), 200);
    setTimeout(() => {
        clearTimeout(window);
        note("customer confirmed");
        setTimeout(() => note("survey sent"), 50);
    }, 150);
    Promise.resolve().then(() => note("order 1042 placed"));
    return 3;
}
