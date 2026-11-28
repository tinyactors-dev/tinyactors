import tinyactors
from simulated_model import SimulatedModel

clock = tinyactors.SimulatedClock()
llm = SimulatedModel(clock)                    # answers in 2 s of simulated time


class Model:
    def receive(self, send):                   # the chart's <send type="model">
        # Read now: the send is readable only in this call.
        sender, sendid, turn = send.sender, send.sendid, send.data["turn"]

        def answered(call):                    # the session went on while the model worked
            if call.exception():
                host.fail(sender, sendid)      # the session gets error.communication
            else:
                sender.send("reply", {"turn": turn, "text": call.result()})

        llm.complete(send.data["history"]).add_done_callback(answered)


store = tinyactors.MemoryStore()               # or SQLiteStore(path), or your database
with open("session.scxml") as file:
    chart = file.read()
with tinyactors.compile_charts([("session.scxml", chart)]) as compiled:
    host = tinyactors.Host(compiled, system="chat", clock=clock, store=store,
                           io_processors={"model": Model()},
                           resident=10,        # at most 10 sessions in memory, the rest in the store
                           log=lambda entry: print(f"{clock.now:g}s {entry.text}"))


def where(actor):
    return "in the store" if actor.id in store.blobs else "in memory"


with host:
    ada = host.spawn("session", name="ada")
    bob = host.spawn("session", name="bob")
    for _ in range(998):
        host.spawn("session")
    host.run_until_idle()
    print(f"{len(store.blobs)} of 1000 sessions in the store")
    print(f"ada is {where(ada)}")

    ada.send("message", {"text": "Find me a flight to Lisbon"})  # wakes ada from the store
    llm.wait(host, 10)
    print(f"ada is {where(ada)}")
    llm.latency = 45  # the model is slow now
    bob.send("message", {"text": "Summarize this 300-page contract"})
    llm.wait(host, 60)
