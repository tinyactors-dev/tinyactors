// An enum imported from another module: its object, its members and its reverse map.
import { OrderState } from "./states.ts";
function label(state: OrderState) { return OrderState[state]; }
console.log(label(OrderState.Paid), OrderState.Cancelled, Object.keys(OrderState).length);
