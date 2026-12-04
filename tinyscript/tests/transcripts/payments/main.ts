import {request} from "tinyscript:host";

type Capture = {id: string, status: string};
type Failure = {name: string, message: string, code?: string};

function capture(payment: string, amount: number): Capture | null {
    try {
        return request("payments.capture", [payment, {amount: amount, currency: "EUR"}]) as Capture;
    } catch (error) {
        const failure = error as Failure;
        const kind = error instanceof Error ? "Error" : typeof error;
        console.log(`capture ${payment} failed (${kind}): ${failure.name} ${failure.code} ${failure.message}`);
        return null;
    }
}

export function main(): string {
    const first = capture("pay_1", 1999);
    const second = capture("pay_2", 500);
    const statuses = [first, second].map((result) => result === null ? "declined" : result.status);
    request("orders.notify", ["ord_77", statuses]);
    return `${statuses[0]} ${statuses[1]}`;
}
