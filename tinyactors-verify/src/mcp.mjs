// `verify mcp`: Verify as an MCP server over stdio, with one tool,
// `verify`, which fuzzes a world as `verify fuzz` does and answers with the
// text the command prints (its notes, then its report) and, as structured
// content, what the text says: the exit status, the new findings, the kept
// ones and the missing pieces. As tinyactors-support's tools do, JSON goes
// only into the structured content, and the tool has an output schema.
// A world's path is relative to the directory the server runs in.

import { relative } from 'node:path';
import { Server } from '@modelcontextprotocol/server';
import { StdioServerTransport } from '@modelcontextprotocol/server/stdio';
import { fuzzCommand } from './fuzz.mjs';

const text = (description) => ({ type: 'string', description });
const number = (description) => ({ type: 'number', description });
const object = (properties, required = []) => ({ type: 'object', properties, required, additionalProperties: false });
const array = (items, description) => ({ type: 'array', items, description });
const nullable = (schema) => ({ ...schema, type: [schema.type, 'null'] });

const finding = object({
  promise: text('the promise broken: its monitor\'s name'), key: nullable(text('what it is about, such as an order\'s or a post\'s key')),
  message: text('what the monitor saw'), file: nullable(text('where it is kept beside the world; null when not kept')),
});
const keptFinding = object({ promise: text('its promise'), key: nullable(text('its key')), file: text('its file beside the world') });

export const TOOL = {
  name: 'verify',
  title: 'Fuzz a tinyactors world',
  description: 'Fuzzes a TinyActors Verify world, as `verify fuzz` does: replays its kept findings first, then runs '
    + 'episodes (a seed each) until the budget is spent, shrinks and keeps each new finding, and explains it step by step. '
    + 'The text is what the command prints: sends no link serves, the findings, and the missing pieces (events the '
    + 'applications wait for that never came, observations no monitor reads). Status 1: a finding or a kept one that '
    + 'still fails; 3: a harness error (a kept finding that does not replay); 0: none.',
  inputSchema: object({
    world: text('the world file, or a directory holding world.xml, relative to the directory the server runs in'),
    seed: number('the first episode\'s seed (default: the world\'s)'),
    budget: number('milliseconds to search for (default 5000); the kept findings are replayed whatever it is'),
    horizon: number('simulated milliseconds per episode (default 600000)'),
    keep: { type: 'boolean', description: 'keep new findings beside the world and delete fixed ones (default true)' },
  }, ['world']),
  outputSchema: object({
    status: number('the exit status of verify fuzz: 1 a finding or a kept one that still fails, 3 a harness error, 0 none'),
    error: nullable(text('why the world did not load or run')),
    episodes: number('the episodes searched'),
    findings: array(finding, 'the new findings'),
    failing: array(keptFinding, 'the kept findings that still fail'),
    fixed: array(keptFinding, 'the kept findings the changed images fixed (their files deleted when keep)'),
    harness: array(keptFinding, 'the kept findings that do not replay'),
    unconnected: array(text('a part, its chart, the type and its events'), 'sends no link serves'),
    neverSent: array(object({ application: text('its name'), chart: text('the chart'), state: nullable(text('the state')), event: text('the event') }),
      'events an application waits for that only the world sends and no episode delivered'),
    unread: array(object({ kind: text('the observation\'s kind'), count: number('how many observations of it the episodes made') }),
      'observation kinds no monitor reads'),
  }, ['status', 'error', 'episodes', 'findings', 'failing', 'fixed', 'harness', 'unconnected', 'neverSent', 'unread']),
};

// The tool's answer to `args`: { content, structuredContent, isError }.
export async function callVerify(args = {}, { cwd = process.cwd(), log = () => {} } = {}) {
  const at = (file) => (file ? relative(cwd, file) : null);
  const empty = { episodes: 0, findings: [], failing: [], fixed: [], harness: [], unconnected: [], neverSent: [], unread: [] };
  if (typeof args.world !== 'string' || !args.world) {
    return { content: [{ type: 'text', text: 'verify: name a world: a world file, or a directory holding world.xml' }],
             structuredContent: { status: 2, error: 'no world named', ...empty }, isError: true };
  }
  const { notes, text: report, status, result } = await fuzzCommand(args.world, {
    seed: args.seed, budget: args.budget ?? 5000, horizon: args.horizon ?? 600_000, keep: args.keep ?? true, log,
  });
  const body = [...notes, report].filter(Boolean).join('\n');
  if (!result) {
    return { content: [{ type: 'text', text: body }],
             structuredContent: { status, error: notes.join('\n').replace(/^verify: /, ''), ...empty }, isError: true };
  }
  const kept = (r) => ({ promise: r.record.promise, key: r.record.key ?? null, file: at(r.file) });
  return {
    content: [{ type: 'text', text: body }],
    structuredContent: {
      status, error: null, episodes: result.episodes,
      findings: result.findings.map((f) => ({ promise: f.finding.promise, key: f.finding.key ?? null, message: f.finding.message, file: f.saved?.kept ? at(f.saved.file) : null })),
      failing: result.failing.map(kept), fixed: result.fixed.map(kept), harness: result.harness.map(kept),
      unconnected: notes.map((line) => line.replace(/^verify: no far end: /, '')),
      neverSent: result.missing?.never ?? [], unread: result.missing?.unread ?? [],
    },
    isError: false,
  };
}

export function mcpServer(options) {
  const server = new Server({ name: 'tinyactors-verify', version: '0.0.0' }, {
    capabilities: { tools: {} },
    instructions: 'TinyActors Verify: the tool `verify` fuzzes a world (a world.xml naming an application\'s charts and the '
      + 'charts around them) and answers with the findings, explained step by step.',
  });
  server.setRequestHandler('tools/list', async () => ({ tools: [TOOL] }));
  server.setRequestHandler('tools/call', async (request) => {
    if (request.params.name !== TOOL.name) {
      return { content: [{ type: 'text', text: `no tool ${request.params.name}: the one tool is verify` }], isError: true };
    }
    return callVerify(request.params.arguments, options);
  });
  return server;
}

// Serves until the client closes standard input; the log goes to standard
// error (standard output carries the protocol).
export async function serveMCP() {
  const server = mcpServer({ log: () => {} });
  await server.connect(new StdioServerTransport());
}
