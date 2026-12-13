// Time for a person: the simulated clock paused, run at a speed (every
// TICK of real time moves it TICK × speed, never past the next deadline),
// or moved to the next deadline. Every move goes through the simulation,
// so its steps reach the stream.

const TICK = 100;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export class Clock {
  constructor(simulation) {
    this.simulation = simulation;
    this.running = false;
    this.speed = 1;
  }

  state() {
    return { now: this.simulation.clock.now, running: this.running, speed: this.speed };
  }

  // Moves to the next deadline; false when there is none.
  async next() {
    const due = this.simulation.nextDeadline;
    if (due === undefined) return false;
    await this.simulation.advance(due);
    return true;
  }

  run(speed = 1) {
    this.speed = speed;
    if (!this.running) {
      this.running = true;
      // a runaway stops the episode and is streamed as `harness`, not logged
      this.loop().catch((error) => { this.running = false; if (!this.simulation.stopped) this.simulation.log(`the clock stopped: ${error.stack}`); });
    }
    this.simulation.emitClock();
  }

  pause() {
    this.running = false;
    this.simulation.emitClock();
  }

  async loop() {
    while (this.running && !this.simulation.closed) {
      await sleep(TICK);
      if (!this.running || this.simulation.closed) break;
      const due = this.simulation.nextDeadline;
      await this.simulation.exclusive(() => this.simulation.advance(Math.min(TICK * this.speed, due ?? Infinity)));
    }
  }
}
