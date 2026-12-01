import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

export const filename = 'ant-avatar.svg';
export const inputLabels = {
  upload: 'Upload the sample photo',
  wait: 'Advance 5 seconds',
  start: 'Let the worker start',
  finish: 'Finish resizing',
  fail: 'Fail the resize',
  disconnect: 'Disconnect the browser',
  reconnect: 'Reconnect the browser',
  refresh: 'Refresh the page',
  stay: 'Keep the browser connected',
};

export function compile(source) {
  return compileCharts([{ name: 'upload.scxml', text: source }], { warningsAsErrors: true });
}

export function canApply(world, input) {
  switch (input) {
    case 'wait': return true;
    case 'stay': return world.connected;
    case 'disconnect': return world.connected;
    case 'reconnect': return !world.connected;
    case 'refresh': return world.connected && world.photo !== null;
    case 'upload': return world.request === null;
    case 'start': return world.queue.length > 0;
    case 'fail':
    case 'finish': return world.worker === 'working';
    default: return false;
  }
}

export async function simulate(compiled, inputs) {
  const clock = new SimulatedClock();
  const world = {
    browser: 'idle',
    connected: true,
    request: null,
    queue: [],
    worker: 'idle',
    photo: null,
    update: null,
  };
  const host = new Host(compiled, {
    system: 'upload-world',
    clock,
    ioProcessors: {
      'urn:upload:database': {
        receive(send) {
          world.photo = { file: filename, status: send.event.slice('photo.'.length) };
        },
      },
      'urn:upload:queue': {
        receive() {
          world.queue.push({ file: filename });
        },
      },
      'urn:upload:browser': {
        receive(send) {
          const status = send.event.slice('photo.'.length);
          if (status !== 'processing') world.update = { status, delivered: world.connected };
          if (world.connected) world.browser = status;
        },
      },
    },
  });
  const frames = [];
  try {
    const actor = host.spawn('upload');
    await host.idle();
    frames.push({ time: clock.now, world: structuredClone(world) });
    for (const input of inputs) {
      if (!canApply(world, input)) throw new Error(`Input cannot run in this world: ${input}`);
      clock.increment(input === 'wait' ? 5000 : 1000);
      switch (input) {
        case 'disconnect': world.connected = false; break;
        case 'reconnect': world.connected = true; break;
        case 'refresh': world.browser = world.photo.status; break;
        case 'upload':
          world.request = { method: 'POST', path: '/photos', status: 202 };
          actor.send('upload.requested');
          break;
        case 'start':
          world.queue.shift();
          world.worker = 'working';
          actor.send('worker.started');
          break;
        case 'fail':
          world.worker = 'failed';
          actor.send('worker.failed');
          break;
        case 'finish':
          world.worker = 'ready';
          actor.send('worker.finished');
          break;
      }
      await host.idle();
      frames.push({ time: clock.now, world: structuredClone(world) });
    }
    return frames;
  } finally {
    host.close();
  }
}
