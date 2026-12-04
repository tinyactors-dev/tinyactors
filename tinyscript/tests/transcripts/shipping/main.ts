import {request} from "tinyscript:host";

type Quote = {carrier: string, price: number};

// The carrier's API is down: the host's fetch fails, and its reply throws the
// TypeError a fetch throws, which the program tells from its own errors.
function quote(order: string): string {
    try {
        const offer = request("shipping.quote", [order]) as Quote;
        return `${offer.carrier} ${offer.price}`;
    } catch (error) {
        if (!(error instanceof TypeError)) throw error;
        return `${error.name} (${Object.keys(error).join(",")}): ${error.message}`;
    }
}

export function main(): string {
    return quote("ord_77");
}
