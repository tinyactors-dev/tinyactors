// An exported enum, declared twice: the declarations merge into one object.
export enum OrderState { Open = 1, Paid, Shipped }
export enum OrderState { Cancelled = 9 }
