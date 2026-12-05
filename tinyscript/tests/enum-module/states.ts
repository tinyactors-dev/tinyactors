// An exported enum, declared twice: the declarations merge into one object. An exported const
// enum: its importers' member reads are its constants.
export enum OrderState { Open = 1, Paid, Shipped }
export enum OrderState { Cancelled = 9 }
export const enum Priority { Low = 1, High = Low | 2 }
