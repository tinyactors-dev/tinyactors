import { components } from './system.mjs';

const descriptions = {
  'http.request': data => {
    if (data.path.includes('?run=again')) return 'Ask to run the report';
    return data.path === '/monitor' ? 'Open Monitor' : 'Open the latest report';
  },
  'schedule.requested': () => 'Start the daily report',
  'report.started': () => 'Start the report job',
  'report.blocked': () => 'A report is already running',
  'report.finished': () => 'The report is ready',
  'notice.send': data => `Look up ${mailbox(data.recipient)}`,
  'delivery.requested': data => `Check whether ${mailbox(data.recipient)} needs a reminder`,
  'delivery.approved': data => `Send a reminder to ${mailbox(data.recipient)}`,
  'delivery.skipped': data => `Skip ${mailbox(data.recipient)}. Already reminded today.`,
};

function mailbox(recipient) {
  return recipient === 'shared' ? 'Support Staff' : 'Staff';
}

function text(tag, value) {
  const element = document.createElement(tag);
  element.textContent = value;
  return element;
}

export function mountMessages(panel, timeLabel) {
  const list = panel.querySelector('ol');
  const label = panel.querySelector('[data-message-run]');
  const empty = panel.querySelector('[data-message-empty]');
  let previousRun;
  let previousMailbox;
  let previousLength = 0;

  return function show(state, run, mailbox) {
    if (run !== previousRun || mailbox !== previousMailbox || state.messages.length < previousLength) {
      list.replaceChildren();
      list.scrollTop = 0;
      previousLength = 0;
    }
    const messages = state.messages.slice(previousLength)
      .filter(message => descriptions[message.event] && (!run || message.run === Number(run)
        && (!message.data.recipient || message.data.recipient === mailbox)));
    previousRun = run;
    previousMailbox = mailbox;
    previousLength = state.messages.length;
    label.textContent = run ? `Run #${run}` : 'All activity';
    list.append(...messages.map(message => {
      const row = document.createElement('li');
      const details = document.createElement('details');
      const summary = document.createElement('summary');
      summary.append(
        text('time', timeLabel(message.time)),
        text('strong', descriptions[message.event](message.data)),
        text('small', `${components[message.from].label} → ${components[message.to].label}`),
      );
      details.append(summary, text('code', `${message.event} ${JSON.stringify(message.data)}`));
      row.append(details);
      return row;
    }));
    empty.hidden = list.childElementCount > 0;
  };
}
