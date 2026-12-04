// What tsc reads about the library. P_t never reads it: libraries are boundaries.
export declare const behaviour: { mutateCart: boolean; wrongReceipt: boolean };
export declare function charge(customer: string, amount: number): { id: string; amount: number; approved: boolean };
export declare function audit(cart: object): boolean;
export declare function loadCart(json: string): any;
