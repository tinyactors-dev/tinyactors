// A stand-in for a model's API, on a simulated clock: each call answers after `latency` ms.
export class SimulatedModel {
  latency = 2_000;
  #calls = [];

  constructor(clock) {
    this.clock = clock;
  }

  // A promise of the model's answer, as a real client returns.
  complete(history) {
    const answer = `here is what I found about "${history.at(-1).text}"`;
    return new Promise((resolve) => this.#calls.push({ at: this.clock.now + this.latency, answer: () => resolve(answer) }));
  }

  // Lets `ms` of simulated time pass, stopping at each of the host's timers and each answer.
  async wait(host, ms) {
    const end = this.clock.now + ms;
    await host.idle();
    while (this.clock.now < end) {
      const timer = this.clock.now + (host.nextDeadline ?? ms);
      this.clock.increment(Math.min(end, timer, ...this.#calls.map((call) => call.at)) - this.clock.now);
      for (const call of this.#calls.filter((call) => call.at <= this.clock.now)) {
        this.#calls.splice(this.#calls.indexOf(call), 1);
        call.answer();
      }
      await host.idle();
    }
  }
}
