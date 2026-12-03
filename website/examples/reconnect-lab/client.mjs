import { compileCharts, Host } from '@tinyactors/wasm';

/** Keep an already-open WebSocket connected. onSocket receives each replacement. */
export function reconnect(source, connectedSocket, onSocket) {
  const url = connectedSocket.url;
  let socket = connectedSocket;

  const ioProcessors = { 'urn:socket': {
    receive({ sender }) {
      const next = new WebSocket(url);
      socket = next;
      let opened = false;

      next.addEventListener('open', async () => {
        if (socket !== next) return;
        const { value } = await sender.state();
        if (socket !== next) return;
        if (value?.recovering !== 'dialing') {
          socket = undefined;
          next.close();
          return;
        }
        opened = true;
        sender.send('socket.opened');
        onSocket(next);
      });

      next.addEventListener('close', () => {
        if (socket !== next) return;
        socket = undefined;
        sender.send(opened ? 'socket.closed' : 'socket.failed');
      });
    },
  } };

  const compiled = compileCharts([{ name: 'connection.scxml', text: source }]);
  let host;
  try {
    host = new Host(compiled, {
      system: 'client',
      ioProcessors,
    });
  } finally {
    compiled.close();
  }
  const actor = host.spawn('connection');
  const detached = new AbortController();
  connectedSocket.addEventListener('close', () => {
    socket = undefined;
    actor.send('socket.closed');
  }, { once: true, signal: detached.signal });

  return () => {
    detached.abort();
    const current = socket;
    socket = undefined;
    current?.close();
    host.close();
  };
}
