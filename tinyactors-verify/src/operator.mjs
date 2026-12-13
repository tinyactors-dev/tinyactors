// The operator: the I/O processor of type `operator`, through which a
// driver chart does what a person running the application does to its
// host. `<send type="operator" event="snapshot|restart|rebuild|deploy">`
// with `{ application }` (default: the world's first application) asks
// for one; the send stays open until the hosts are idle, when the
// simulation does it (`take`) and answers `operator.done` `{ action,
// application, ... }` or `operator.refused` `{ action, application,
// reason }`. A host cannot be snapshot from a handler, so nothing is done
// here.

const SETTLED = Promise.resolve();
export const OPERATOR_TYPE = 'operator';
export const ACTIONS = ['snapshot', 'restart', 'rebuild', 'deploy'];

export class Operator {
  constructor() {
    this.pending = [];
  }

  receive(send) {
    this.pending.push(send);
    return SETTLED; // open until the simulation answers it
  }

  // The asks waiting, oldest first; each is the simulation's to answer.
  take() {
    return this.pending.splice(0);
  }
}
