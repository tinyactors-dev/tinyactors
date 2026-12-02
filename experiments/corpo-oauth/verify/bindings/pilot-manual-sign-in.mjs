// The manual-sign-in binding (verify/contracts/processors.xsd, manual-sign-in), for
// the third-party pilot's phase B (verify/pilot/PHASES.md): a person signs in
// at the target on their own device, and this binding is how the verifier
// talks to them, in the terminal the run is in. Written against the contract
// only. It never asks for, reads or stores the person's credentials: it shows
// a user code and a URL, takes back a URL the person copies, and asks
// questions about what they saw.
//
// Not run in phase A. Wiring: a descriptor names it
//   <v:binding name="manual-sign-in" module="../bindings/pilot-manual-sign-in.mjs"/>
// and a runner that knows the name passes {target, network, input, output}
// (input and output default to the process's stdin and stdout).
import {createInterface} from 'node:readline/promises';

const ANSWER_TIMEOUT_MS = 15 * 60 * 1000;

export function manualSignInBinding({input = process.stdin, output = process.stdout} = {}) {
  const lines = createInterface({input, output, terminal: false});
  const say = text => output.write(text + '\n');
  async function ask(question) {
    let timer;
    const timeout = new Promise((_, reject) => { timer = setTimeout(() => reject(Error('no answer within ' + ANSWER_TIMEOUT_MS / 60000 + ' minutes')), ANSWER_TIMEOUT_MS); });
    try { return (await Promise.race([lines.question(question), timeout])).trim(); } finally { clearTimeout(timer); }
  }
  return {
    async perform(event, data, context) {
      const label = data.label === undefined ? {} : {label: data.label};
      try {
        switch (event) {
          case 'manual-sign-in.device': {
            say('');
            say('--- Device sign-in requested by the verifier ---');
            say(`Client:            ${data.client_id}`);
            if (data.scope) say(`Scope:             ${data.scope}`);
            say(`Open:              ${data.verification_uri_complete || data.verification_uri}`);
            say(`Enter the code:    ${data.user_code}   (expires in ${data.expires_in} s)`);
            if (data.instructions) say(data.instructions);
            say('Sign in with your own account on your own device. Then type approved, denied or abandoned here.');
            // The outcome comes later, as an event: the chart is polling meanwhile.
            ask('> ').then(answer => {
              const outcome = ['approved', 'denied', 'abandoned'].includes(answer) ? answer : 'abandoned';
              context.deliver('manual-sign-in.outcome', {...label, outcome, at: new Date().toISOString()});
            }, () => context.deliver('manual-sign-in.outcome', {...label, outcome: 'abandoned', at: new Date().toISOString()}));
            return ['manual-sign-in.shown', {...label, shown_to: 'terminal', at: new Date().toISOString()}];
          }
          case 'manual-sign-in.browser': {
            say('');
            say('--- Browser sign-in requested by the verifier ---');
            say('Open this URL in your own browser, sign in and ' + (data.consent === 'deny' ? 'REFUSE' : 'approve') + ':');
            say(data.url);
            say(`Your browser will then be sent to ${data.redirect_uri} (the page may not load). Copy the whole address from the address bar and paste it here.`);
            if (data.instructions) say(data.instructions);
            const url = await ask('URL> ');
            if (!url) return ['manual-sign-in.failed', {...label, reason: 'no URL was given'}];
            return ['manual-sign-in.returned', {...label, url}];
          }
          case 'manual-sign-in.ask': {
            say('');
            say(data.question);
            say('Answer with one of: ' + data.choices.join(', ') + ' (optionally followed by a note after a colon)');
            const answer = await ask('> ');
            const [choice, ...note] = answer.split(':');
            if (!data.choices.includes(choice.trim())) return ['manual-sign-in.failed', {...label, reason: 'the answer ' + JSON.stringify(answer) + ' is not one of the choices'}];
            return ['manual-sign-in.answered', {...label, answer: choice.trim(), ...(note.length ? {note: note.join(':').trim()} : {})}];
          }
          default: throw Error('manual-sign-in: unknown request ' + event);
        }
      } catch (error) {
        if (/unknown request/.test(error.message)) throw error;
        return ['manual-sign-in.failed', {...label, reason: String(error.message || error)}];
      }
    },
    close() { lines.close(); },
  };
}

export function createBinding(name, context) {
  if (name === 'manual-sign-in') return manualSignInBinding(context);
  throw Error('pilot-manual-sign-in: no binding ' + name);
}
