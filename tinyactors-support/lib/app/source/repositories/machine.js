// The repository browser's behaviour, as a statechart (xstate 5): where the
// view is, what it has read, when it asks again. It touches no DOM and no
// timer of its own: reading is the `call` actor (a tools/call through the
// host, or a test's stand-in), time is xstate's clock (the browser's, or a
// SimulatedClock), and "now" for the times it records is `input.now`. So the
// same chart runs in the app and in node (test/repositories-machine.test.mjs),
// where a test moves the clock on and sees each poll.
//
// Three regions run side by side:
//   catalog  the repositories, read once at START whatever the tool was: the
//            way back up needs them
//   host     the tool the host called: its input says where to go and its
//            result what is there; with no result in FALLBACK_MS the view goes
//            where the input points and reads for itself
//   view     repos | branches | commits, a commit open over the commits; a
//            branch's commits are asked again with `since` while the view is
//            shown, paused while it is hidden, and asked again when GitHub
//            said after a failure
import { assign, enqueueActions, fromPromise, setup } from 'xstate';

export const FIRST_BRANCHES = 4;     // the branches shown before "See more"
export const POLL_MS = 5000;         // the least time between two asks of a branch's commits
export const KEPT = 200;             // the commits a branch's view keeps
export const FALLBACK_MS = 1500;     // how long the host's result is waited for

const fresh = () => ({ branches: null, defaultBranch: null, total: 0, branchesError: null, showAll: false, branchFilter: '' });
const watching = () => ({ commits: null, commitsError: null, arrived: [], open: null, checkedAt: null, pollAfter: 0, retryAfter: 0, failedAt: null });

// A branch's commits: the first answer whole, each later one the commits
// newer than the newest shown (all of the newest when the answer could not
// hold them all, or the branch was rewritten); those not shown before have
// arrived.
function took(context, data, now) {
  const first = context.commits === null;
  const incoming = data.commits ?? [];
  const known = new Set((context.commits ?? []).map((c) => c.sha));
  const commits = first || data.truncated ? [...incoming] : [...incoming, ...context.commits].slice(0, KEPT);
  return {
    commits, commitsError: null, failedAt: null,
    arrived: first ? [] : incoming.filter((c) => !known.has(c.sha)).map((c) => c.sha),
    checkedAt: data.checkedAt ?? new Date(now()).toISOString(), pollAfter: Number(data.pollAfter) || 0,
    ...(first ? { repo: data.repo ?? context.repo, branch: data.branch ?? context.branch } : {}),
  };
}

export const repositoriesMachine = setup({
  actors: {
    // ({input: {name, args}}) => {data, text, refused}: the app provides the host's tools/call
    call: fromPromise(async () => { throw new Error('no host to call'); }),
  },
  delays: {
    poll: ({ context }) => Math.max(POLL_MS, context.pollAfter * 1000),
    retry: ({ context }) => Math.max(POLL_MS, context.retryAfter * 1000),
    fallback: FALLBACK_MS,
  },
  guards: {
    hasResult: ({ event }) => !!event.result,
    hidden: ({ context }) => context.hidden,
    refused: ({ event }) => event.output.refused,
    // GitHub did not answer (or the call never reached the server): ask again later
    unavailable: ({ event }) => event.output.refused && (event.output.data.answer === 'failed' || !event.output.data.answer),
    open: ({ context }) => context.open !== null,
    atRepos: ({ context }) => context.repo === null,
    named: ({ event }) => !!event.args?.repo,
  },
  actions: {
    enterRepo: assign(({ context, event }) => ({
      ...(context.repo === event.repo ? {} : fresh()), branchesError: null,
      repo: event.repo, branch: null, ...watching(),
      ...(event.result ? { repo: event.result.repo ?? event.repo, branches: event.result.branches ?? [], defaultBranch: event.result.defaultBranch ?? null,
                           total: event.result.total ?? event.result.branches?.length ?? 0 } : {}),
    })),
    enterBranch: assign(({ context, event }) => ({
      ...(context.repo === event.repo ? {} : fresh()),
      repo: event.repo, branch: event.branch ?? null, ...watching(),
      ...(event.result ? took({ ...context, commits: null, repo: event.repo, branch: event.branch ?? null }, event.result, context.now) : {}),
    })),
    leave: assign(() => ({ repo: null, branch: null, ...watching() })),
    // the host's result names the repository and the branch as the server resolved them
    followResult: enqueueActions(({ context, event, enqueue }) => {
      const data = event.result?.structuredContent ?? {};
      if (Array.isArray(data.repositories) && !context.repos) enqueue.assign({ repos: data.repositories });
      if (Array.isArray(data.branches) && data.repo) enqueue.raise({ type: 'OPEN_REPO', repo: data.repo, result: data });
      if (Array.isArray(data.commits) && data.repo) enqueue.raise({ type: 'OPEN_BRANCH', repo: data.repo, branch: data.branch, result: data });
    }),
  },
}).createMachine({
  id: 'repositories',
  type: 'parallel',
  context: ({ input = {} }) => ({
    now: input.now ?? Date.now,
    hidden: !!input.hidden,
    repos: null, reposError: null,
    repo: null, branch: null,
    ...fresh(), ...watching(),
  }),
  on: {
    HIDDEN: { actions: assign({ hidden: true }) },
    SHOWN: { actions: assign({ hidden: false }) },
  },
  states: {
    catalog: {
      initial: 'idle',
      states: {
        idle: { on: { START: 'reading' } },
        reading: {
          invoke: {
            src: 'call', input: { name: 'list_repositories', args: {} },
            onDone: [
              { guard: 'refused', target: 'failed', actions: assign(({ event }) => ({ reposError: event.output.text || 'The repositories could not be read.' })) },
              { target: 'read', actions: assign(({ context, event }) => ({ repos: context.repos ?? event.output.data.repositories ?? [], reposError: null })) },
            ],
          },
        },
        read: {},
        failed: { on: { START: 'reading' } },
      },
    },

    host: {
      initial: 'idle',
      states: {
        idle: { on: { TOOL_INPUT: { guard: 'named', target: 'awaiting', actions: assign(({ event }) => ({ toolArgs: event.args })) } } },
        // the result is on its way; if it does not come, the input says where to go
        awaiting: {
          after: {
            fallback: {
              target: 'idle',
              actions: enqueueActions(({ context, enqueue }) => {
                const args = context.toolArgs;
                if (args.branch !== undefined || 'since' in args) enqueue.raise({ type: 'OPEN_BRANCH', repo: args.repo, branch: args.branch ?? null });
                else enqueue.raise({ type: 'OPEN_REPO', repo: args.repo });
              }),
            },
          },
          on: { TOOL_RESULT: { target: 'idle', actions: 'followResult' } },
        },
      },
      on: { TOOL_RESULT: { actions: 'followResult' } },
    },

    view: {
      initial: 'repos',
      on: {
        GO_REPOS: { target: '.repos', actions: 'leave' },
        OPEN_REPO: [
          { guard: 'hasResult', target: '.branches.shown', reenter: true, actions: 'enterRepo' },
          { target: '.branches.reading', reenter: true, actions: 'enterRepo' },
        ],
        OPEN_BRANCH: [
          { guard: 'hidden', target: '.commits.paused', reenter: true, actions: 'enterBranch' },
          { guard: 'hasResult', target: '.commits.waiting', reenter: true, actions: 'enterBranch' },
          { target: '.commits.asking', reenter: true, actions: 'enterBranch' },
        ],
      },
      states: {
        repos: {},
        branches: {
          initial: 'reading',
          on: {
            UP: { target: 'repos', actions: 'leave' },
            SEE_MORE: { actions: assign({ showAll: true }) },
            SEE_LESS: { actions: assign({ showAll: false, branchFilter: '' }) },
            FILTER: { actions: assign(({ event }) => ({ branchFilter: event.text ?? '' })) },
          },
          states: {
            reading: {
              invoke: {
                src: 'call', input: ({ context }) => ({ name: 'list_branches', args: { repo: context.repo } }),
                onDone: [
                  { guard: 'refused', target: 'failed', actions: assign(({ event }) => ({ branchesError: event.output.text || 'The branches could not be read.' })) },
                  { target: 'shown', actions: assign(({ context, event }) => {
                    const data = event.output.data;
                    return { repo: data.repo ?? context.repo, branches: data.branches ?? [], defaultBranch: data.defaultBranch ?? null,
                             total: data.total ?? data.branches?.length ?? 0 };
                  }) },
                ],
              },
            },
            shown: {},
            failed: {},
          },
        },
        commits: {
          initial: 'asking',
          on: {
            UP: [
              { guard: 'open', actions: assign({ open: null }) },
              { target: '#repositories.view.branches.reading', actions: assign(({ context }) => ({ branch: null, ...watching(), repo: context.repo })) },
            ],
            OPEN_COMMIT: { actions: assign(({ event }) => ({ open: event.sha })) },
            CLOSE_COMMIT: { actions: assign({ open: null }) },
            // newer is up the list, older down it
            NEWER: { guard: 'open', actions: assign(({ context }) => ({ open: context.commits[context.commits.findIndex((c) => c.sha === context.open) - 1]?.sha ?? context.open })) },
            OLDER: { guard: 'open', actions: assign(({ context }) => ({ open: context.commits[context.commits.findIndex((c) => c.sha === context.open) + 1]?.sha ?? context.open })) },
            HIDDEN: { target: '.paused', actions: assign({ hidden: true }) },
          },
          states: {
            asking: {
              invoke: {
                src: 'call',
                input: ({ context }) => {
                  const since = context.commits?.[0]?.sha;
                  return { name: 'list_commits', args: { repo: context.repo, ...(context.branch ? { branch: context.branch } : {}), ...(since ? { since } : {}) } };
                },
                onDone: [
                  { guard: 'unavailable', target: 'unavailable', actions: assign(({ context, event }) => ({
                    retryAfter: Number(event.output.data.retryAfter) || 30, failedAt: context.now(),
                    commitsError: context.commits ? null : event.output.text || 'GitHub did not answer.' })) },
                  { guard: 'refused', target: 'failed', actions: assign(({ event }) => ({ commitsError: event.output.text || 'The commits could not be read.' })) },
                  { target: 'waiting', actions: assign(({ context, event }) => took(context, event.output.data, context.now)) },
                ],
              },
            },
            waiting: { after: { poll: 'asking' } },
            unavailable: { after: { retry: 'asking' } },
            paused: { on: { SHOWN: { target: 'asking', actions: assign({ hidden: false }) }, HIDDEN: {} } },
            // refused for good (no such branch): nothing to ask again
            failed: { on: { HIDDEN: {} } },
          },
        },
      },
    },
  },
});

// What the view shows of a snapshot: the level, the live state, the commit open.
export function shown(snapshot) {
  const { context } = snapshot;
  const view = snapshot.matches({ view: 'commits' }) ? 'commits' : snapshot.matches({ view: 'branches' }) ? 'branches' : 'repos';
  const live = view !== 'commits' ? null
    : snapshot.matches({ view: { commits: 'paused' } }) ? 'paused'
    : snapshot.matches({ view: { commits: 'unavailable' } }) || snapshot.matches({ view: { commits: 'failed' } }) ? 'unavailable'
    : context.checkedAt ? 'live' : 'checking';
  const retryAt = live === 'unavailable' && context.failedAt ? context.failedAt + Math.max(POLL_MS, context.retryAfter * 1000) : null;
  return { ...context, view, live, retryAt, open: view === 'commits' ? context.open : null };
}
