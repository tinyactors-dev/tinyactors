// MessageChannel, MessagePort and MessageEvent (the HTML standard's channel messaging). main returns
// 0, or the number of the first check that failed; each check gives the same result under Node.js.
function typeError(make) {
  try { make(); } catch (error) { return error instanceof TypeError; }
  return false;
}

// The next count messages a port receives, through its onmessage handler.
function inbox(port, count) {
  return new Promise((resolve) => {
    const events = [];
    port.onmessage = (event) => {
      events.push(event);
      if (events.length === count) resolve(events);
    };
  });
}

export async function main() {
  const channel = new MessageChannel();
  const { port1, port2 } = channel;
  if (!(port1 instanceof MessagePort) || !(port2 instanceof EventTarget) || port1 === port2 || channel.port1 !== port1) return 1;
  if (Object.prototype.toString.call(channel) !== "[object MessageChannel]" ||
      Object.prototype.toString.call(port1) !== "[object MessagePort]") return 2;

  // A checkout posts an order to its fulfilment port: the messages arrive later, in order, as copies.
  const order = { id: 41, lines: [{ sku: "A-7", quantity: 2 }], total: 18.5 };
  const arriving = inbox(port1, 2);
  let delivered = false;
  arriving.then(() => { delivered = true; });
  port2.postMessage(order);
  port2.postMessage("paid");
  if (delivered) return 3;
  const [first, second] = await arriving;
  if (!(first instanceof MessageEvent) || !(first instanceof Event) || first.type !== "message") return 4;
  if (first.data === order || JSON.stringify(first.data) !== JSON.stringify(order) || second.data !== "paid") return 5;
  if (first.target !== port1 || typeof port1.onmessage !== "function") return 6;

  // The other direction, with a listener: messages wait until start().
  const replies = [];
  const replied = new Promise((resolve) => {
    port2.addEventListener("message", (event) => {
      replies.push(event.data.status);
      if (replies.length === 2) resolve();
    });
  });
  port1.postMessage({ status: "picked" });
  port1.postMessage({ status: "shipped" });
  port2.start();
  await replied;
  if (replies.join() !== "picked,shipped") return 7;

  // React's scheduler: onmessage set once, each postMessage(null) runs it as a later task.
  const scheduler = new MessageChannel();
  let work = 0;
  const flushed = new Promise((resolve) => {
    scheduler.port1.onmessage = (event) => {
      if (event.data !== null) return;
      work += 1;
      if (work < 3) scheduler.port2.postMessage(null);
      else resolve();
    };
  });
  scheduler.port2.postMessage(null);
  if (work !== 0) return 8;
  await flushed;
  if (work !== 3) return 9;
  scheduler.port1.onmessage = null;
  if (scheduler.port1.onmessage !== null) return 10;

  // A message that cannot be cloned is a DataCloneError.
  try {
    port1.postMessage(() => 1);
    return 11;
  } catch (error) {
    if (!(error instanceof DOMException) || error.name !== "DataCloneError") return 11;
  }

  // MessageEvent made by hand.
  const made = new MessageEvent("message", { data: { id: 7 }, origin: "https://shop.example", lastEventId: "12" });
  if (made.data.id !== 7 || made.origin !== "https://shop.example" || made.lastEventId !== "12" || made.source !== null) return 12;
  const empty = new MessageEvent("refund");
  if (empty.data !== null || empty.origin !== "" || empty.lastEventId !== "" || !Array.isArray(empty.ports) || empty.ports.length !== 0) return 13;
  if (empty.type !== "refund" || empty.isTrusted !== false) return 14;

  // Constructors and receivers.
  if (!typeError(() => new MessagePort()) || !typeError(() => MessageChannel()) || !typeError(() => new MessageEvent())) return 15;
  if (MessageChannel.length !== 0 || MessageEvent.length !== 1) return 16;
  if (!(MessagePort.prototype instanceof EventTarget) || Object.getPrototypeOf(MessageEvent.prototype) !== Event.prototype) return 17;

  // A closed port posts and receives nothing, and closing twice is no error.
  port1.close();
  port1.close();
  port2.postMessage("late");
  port1.postMessage("late");
  port2.close();
  scheduler.port1.close();
  scheduler.port2.close();
  return 0;
}
