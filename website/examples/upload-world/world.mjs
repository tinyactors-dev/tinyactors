import { compileCharts, Host, SimulatedClock } from '@tinyactors/wasm';

export const filename = 'photo.jpg';
export const inputLabels = {
  upload: 'Upload a photo',
  start: 'Start the worker',
  fail: 'Make the worker fail',
  finish: 'Finish the resize',
  wait: 'Advance 5 seconds',
};

export function compile(source) {
  return compileCharts([{ name: 'upload.scxml', text: source }], { warningsAsErrors: true });
}

export function canApply(world, input) {
  switch (input) {
    case 'wait': return true;
    case 'upload': return world.request === null;
    case 'start': return world.queue.length > 0 && world.worker.status !== 'working';
    case 'fail':
    case 'finish': return world.worker.status === 'working';
    default: return false;
  }
}

export async function simulate(compiled, inputs, retryOnce) {
  const clock = new SimulatedClock();
  const world = {
    browser: 'idle',
    request: null,
    queue: [],
    worker: { status: 'idle', attempt: null },
    photo: null,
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
        receive(send) {
          world.queue.push({ file: filename, attempt: send.data.attempt });
        },
      },
      'urn:upload:browser': {
        receive(send) {
          world.browser = send.event.slice('photo.'.length);
        },
      },
    },
  });
  const frames = [];
  try {
    const actor = host.spawn('upload', { params: { retryOnce } });
    await host.idle();
    frames.push({ time: clock.now, world: structuredClone(world) });
    for (const input of inputs) {
      if (!canApply(world, input)) throw new Error(`Input cannot run in this world: ${input}`);
      clock.increment(input === 'wait' ? 5000 : 1000);
      switch (input) {
        case 'upload':
          world.request = { method: 'POST', path: '/photos', status: 202 };
          actor.send('upload.requested');
          break;
        case 'start': {
          const job = world.queue.shift();
          world.worker = { status: 'working', attempt: job.attempt };
          actor.send('worker.started');
          break;
        }
        case 'fail':
          world.worker.status = 'failed';
          actor.send('worker.failed');
          break;
        case 'finish':
          world.worker.status = 'ready';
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
