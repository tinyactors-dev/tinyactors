from concurrent.futures import Future


class SimulatedModel:
    """A stand-in for a model's API, on a simulated clock: each call answers after `latency` seconds."""

    def __init__(self, clock):
        self.clock = clock
        self.latency = 2
        self.calls = []

    def complete(self, history):
        """A future of the model's answer, as a real client returns."""
        call = Future()
        answer = f'here is what I found about "{history[-1]["text"]}"'
        self.calls.append((self.clock.now + self.latency, call, answer))
        return call

    def wait(self, host, seconds):
        """Lets `seconds` of simulated time pass, stopping at each of the host's timers and each answer."""
        end = self.clock.now + seconds
        host.run_until_idle()
        while self.clock.now < end:
            timer = self.clock.now + (host.next_deadline if host.next_deadline is not None else seconds)
            self.clock.increment(min(end, timer, *(at for at, _, _ in self.calls)) - self.clock.now)
            for due in [due for due in self.calls if due[0] <= self.clock.now]:
                self.calls.remove(due)
                due[1].set_result(due[2])
            host.run_until_idle()
