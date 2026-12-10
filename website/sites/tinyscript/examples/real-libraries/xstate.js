import { createMachine, createActor } from "xstate";

const checkoutMachine = createMachine({
  id: "checkout",
  initial: "cart",
  context: { total: 0, attempts: 0 },
  states: {
    cart: {
      on: {
        ADD: ({ context, event }) => ({ context: { ...context, total: context.total + event.cents } }),
        PAY: { target: "authorizing" },
      },
    },
    authorizing: {
      on: {
        FAIL: ({ context }) => ({ target: "cart", context: { ...context, attempts: context.attempts + 1 } }),
        OK: { target: "settled" },
      },
    },
    settled: { type: "final" },
  },
});

export function main() {
  let sum = 0;
  for (let i = 0; i < 40; i++) {
    const actor = createActor(checkoutMachine).start();
    actor.send({ type: "ADD", cents: 1995 });
    actor.send({ type: "ADD", cents: 4500 });
    actor.send({ type: "PAY" });
    actor.send({ type: "FAIL" });
    actor.send({ type: "PAY" });
    actor.send({ type: "OK" });
    const snap = actor.getSnapshot();
    sum += snap.context.total + snap.context.attempts;
    actor.stop();
  }
  return sum;
}
