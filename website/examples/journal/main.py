import asyncio
import contextlib
import json

import tinyactors

journal = []


def apply(host, entry):
    if "spawn" in entry:
        host.spawn(entry["spawn"], name=entry["name"])
    else:
        host.send(entry["send"])


def record(host, entry):
    """Every input goes through record(): the host's time, then the input."""
    line = json.dumps({"at": host.now(), **entry})
    journal.append(line)  # in production: append to a file or a table first
    apply(host, json.loads(line))


class Payments:
    """A stand-in for the payment provider: it charges a card once per key."""

    def __init__(self):
        self.requests = []
        self.cards = {}

    def receive(self, send):
        self.requests.append(send.data["key"])
        self.cards.setdefault(send.data["key"], send.data["amount"])


class Nobody:
    def receive(self, send):  # charges nobody
        pass


async def replay(stack, image, lines):
    """Replay journal lines into a new host whose processor does nothing."""
    replay_clock = tinyactors.SimulatedClock()
    host = await stack.enter_async_context(
        tinyactors.Host(image, system="shop", clock=replay_clock, io_processors={"payments": Nobody()}))
    for line in lines:
        entry = json.loads(line)
        replay_clock.increment(entry["at"] - host.now())
        await host.idle()
        apply(host, entry)
        await host.idle()
    return host


async def describe(name, host):
    actor = host.actor("order-1")
    value = (await actor.state())["value"]
    variables = (await actor.context())["variables"]
    print(f'{name}: {json.dumps(value)} after {variables["attempts"]} attempts, '
          f'{", ".join(variables["items"])}')


async def main():
    with open("order.scxml") as file:
        chart = file.read()
    with tinyactors.compile_charts([("order.scxml", chart)]) as compiled:
        image = compiled.image

    payments = Payments()
    order = {"target": "tinyactors://shop/@order-1"}
    clock = tinyactors.SimulatedClock()
    async with tinyactors.Host(image, system="shop", clock=clock,
                               io_processors={"payments": payments}) as live:
        record(live, {"spawn": "order", "name": "order-1"})
        record(live, {"send": {**order, "event": "add", "data": {"sku": "pen"}}})
        record(live, {"send": {**order, "event": "add", "data": {"sku": "notebook"}}})
        record(live, {"send": {**order, "event": "checkout"}})
        await live.idle()
        clock.increment(30)  # no answer: the chart charges again, with the same key
        await live.idle()
        clock.increment(5)
        record(live, {"send": {**order, "event": "paid"}})  # the provider's webhook
        await live.idle()

        async with contextlib.AsyncExitStack() as stack:
            replayed = await replay(stack, image, journal)
            # Go on from the replay on the runtime's clock, with the real processor.
            restored = await stack.enter_async_context(
                tinyactors.Host.restore(replayed.snapshot(), image, system="shop",
                                        io_processors={"payments": payments}))
            for name, host in [("live", live), ("replay", replayed), ("restored", restored)]:
                await describe(name, host)
            print(f'{len(journal)} inputs journaled; {len(payments.requests)} charge requests, '
                  f'cards charged: {", ".join(str(c) for c in payments.cards.values())}')

    # A crash after the first charge, before its answer: the journal ends at the checkout.
    async with contextlib.AsyncExitStack() as stack:
        before_answer = await replay(stack, image, journal[:4])
        crash_clock = tinyactors.SimulatedClock()
        recovered = await stack.enter_async_context(
            tinyactors.Host.restore(before_answer.snapshot(), image, system="shop", clock=crash_clock,
                                    io_processors={"payments": payments}))
        crash_clock.increment(30)  # the chart's timer charges again, with the same key
        await recovered.idle()
        crashed = recovered.actor("order-1")
        value = (await crashed.state())["value"]
        variables = (await crashed.context())["variables"]
        print(f'after a crash: {json.dumps(value)} after {variables["attempts"]} attempts; '
              f'{len(payments.requests)} charge requests, '
              f'cards charged: {", ".join(str(c) for c in payments.cards.values())}')


asyncio.run(main())
