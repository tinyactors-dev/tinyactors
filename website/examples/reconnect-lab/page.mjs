import { liveChart } from '/assets/components/live-chart.mjs';
import { promptEditor } from '/assets/homepage/editor.mjs';
import { node } from '/assets/homepage/motion.mjs';
import { createLab } from './socket.mjs';

const seconds = ms => `${ms / 1000}s`;

function button(label, action, primary = false) {
  const element = node('button', `ta-btn ta-btn--sm ta-btn--${primary ? 'primary' : 'secondary'}`, label);
  element.type = 'button';
  element.addEventListener('click', action);
  return element;
}

function section(label, className = '') {
  const element = node('section', className);
  element.append(node('h3', 'motion__panel-label', label));
  return element;
}

function stylesheet(href) {
  const style = document.createElement('link');
  style.rel = 'stylesheet';
  style.href = href;
  const loaded = new Promise((resolve, reject) => {
    style.onload = resolve;
    style.onerror = () => reject(new Error(`Could not load ${href}`));
  });
  document.head.append(style);
  return loaded;
}

export async function mount(host) {
  try {
    const [source] = await Promise.all([
      fetch('/assets/homepage/connection.scxml').then(response => {
        if (!response.ok) throw new Error('Could not load the WebSocket chart');
        return response.text();
      }),
      stylesheet('/assets/homepage/scenes.css'),
      stylesheet('/vendor/scxmljs/dist/themes/tinyactors.css'),
    ]);
    await run(host, source);
  } catch (error) {
    console.error(error);
    host.append(node('p', 'prose', 'The simulation could not load. The test below runs the same chart.'));
  }
}

async function run(host, source) {
  let lab = createLab(source);
  let snapshot;
  let busy = false;
  const root = node('div', 'ta-instrument motion socket-lab');
  root.setAttribute('data-presence-aside', '');
  const errorNote = node('p', 'socket-lab__error');
  errorNote.setAttribute('role', 'alert');

  async function act(action) {
    if (busy) return;
    busy = true;
    const focused = document.activeElement;
    try {
      await action();
      render(await lab.read());
      if (focused === drop && drop.disabled) advance.focus({ preventScroll: true });
      if (focused === advance && snapshot.pending) opened.focus({ preventScroll: true });
      else if ((focused === advance && advance.disabled) || focused === opened || focused === failed) {
        (advance.disabled ? reset : advance).focus({ preventScroll: true });
      }
    } catch (error) {
      console.error(error);
      errorNote.textContent = 'This step could not run. Reset the simulation to try again.';
    } finally {
      busy = false;
    }
  }

  const editorPane = node('div', 'socket-lab__editor');
  const editor = promptEditor();
  editor.label.setAttribute('role', 'status');
  const drop = button('Drop connection', () => act(() => lab.drop()), true);
  editor.status.append(drop);

  const socket = section('Socket stand-in', 'socket-lab__socket');
  const request = node('p');
  const opened = button('Connection opened', () => act(() => lab.reply(true)), true);
  const failed = button('Attempt failed', () => act(() => lab.reply(false)));
  const replyActions = node('div', 'socket-lab__actions');
  replyActions.append(opened, failed);
  socket.append(request, replyActions);
  editorPane.append(editor.element, socket);

  const strip = node('div', 'socket-lab__strip');
  const clock = section('Simulated clock');
  const time = node('output', 'socket-lab__time');
  const advance = button('Advance', () => act(() => lab.advance(snapshot.timers[0])), true);
  const reset = button('Reset', () => act(() => {
    lab.close();
    lab = createLab(source);
    errorNote.textContent = '';
    chart.restart();
  }));
  const timeActions = node('div', 'socket-lab__actions');
  timeActions.append(advance, reset);
  clock.append(time, timeActions);

  const timerPane = section('Pending timers');
  const timers = node('ul');
  timerPane.append(timers);

  const messagePane = section('Messages');
  const messages = node('ol');
  messagePane.append(messages);
  strip.append(clock, timerPane, messagePane);

  const diagram = node('details', 'motion__chart socket-lab__diagram');
  const summary = node('summary', 'motion__panel-label', 'WebSocket statechart');
  const selectedEvent = node('code', 'socket-lab__event');
  const frame = node('div', 'motion__chart-frame');
  diagram.append(summary, selectedEvent, frame);
  const narrow = matchMedia('(max-width: 700px)');
  diagram.open = !narrow.matches;
  root.append(editorPane, strip, diagram);
  host.append(root, errorNote);
  const chart = liveChart(source, frame);

  function render(next) {
    snapshot = next;
    const { now, value, timers: scheduled, pending, latestEvent, messages: recent } = next;
    root.dataset.connection = value === 'online' ? 'online' : value?.recovering === 'dialing' ? 'dialing' : 'broken';
    editor.label.textContent = value === 'online' ? 'Connected' : value === 'offline' ? 'Offline' : 'Reconnecting';
    drop.disabled = value !== 'online';
    request.textContent = pending ? `Attempt ${pending} is waiting for a reply.` : 'No open request.';
    replyActions.hidden = !pending;
    time.textContent = seconds(now);
    advance.textContent = scheduled.length ? `Advance to ${seconds(scheduled[0].due)}` : 'No timer to advance';
    advance.disabled = !scheduled.length;
    timers.replaceChildren(...(scheduled.length
      ? scheduled.map(timer => {
        const label = timer.event === 'retry.elapsed' ? 'Retry' : 'Give up';
        const item = node('li');
        item.append(node('span', '', label), node('code', '', seconds(timer.due)));
        return item;
      })
      : [node('li', '', 'No pending timers.')]));
    messages.replaceChildren(...(recent.length
      ? recent.map(({ at, route, message }) => {
        const item = node('li');
        const byline = node('small', 'socket-lab__route', route);
        item.append(node('code', '', seconds(at)), node('span', '', message), byline);
        return item;
      })
      : [node('li', '', 'Messages will appear here.')]));
    selectedEvent.textContent = latestEvent ?? '';
    selectedEvent.hidden = !latestEvent;
    chart.show(value, latestEvent ? [latestEvent] : []);
  }

  await act(() => {});
}
