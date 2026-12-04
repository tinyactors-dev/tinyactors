// Re-exports types only: never evaluated either.
console.log("shapes evaluated");
export type { Order as Purchase } from "./types.ts";
export type * from "./types.ts";
export type * as Kinds from "./types.ts";
