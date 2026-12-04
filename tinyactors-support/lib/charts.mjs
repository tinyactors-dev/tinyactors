// The charts, compiled once per process, and the host's modules: the
// functions the "node" charts call. Each chart calls the helpers of one
// module, `lib` (charts/modules/lib.mjs) or `<chart>Lib`
// (charts/modules/<chart>.mjs, which re-exports lib's), as
// `issueLib.replyTo(_event)`; a module's function is called with the
// session as `this`, its arguments and its result copied. Warnings are
// errors: core's own.

import { readdirSync, readFileSync } from 'node:fs';
import { compileCharts } from '@tinyactors/node';
import * as lib from '../charts/modules/lib.mjs';
import * as issue from '../charts/modules/issue.mjs';
import * as project from '../charts/modules/project.mjs';
import * as tracker from '../charts/modules/tracker.mjs';
import * as upload from '../charts/modules/upload.mjs';
import * as user from '../charts/modules/user.mjs';

const CHARTS = new URL('../charts/', import.meta.url);

export const modules = {
  lib: { ...lib }, issueLib: { ...issue }, projectLib: { ...project },
  trackerLib: { ...tracker }, uploadLib: { ...upload }, userLib: { ...user },
};

export function compile() {
  const sources = readdirSync(CHARTS).filter((f) => f.endsWith('.scxml')).sort()
    .map((name) => ({ name, text: readFileSync(new URL(name, CHARTS), 'utf8') }));
  return compileCharts(sources, { warningsAsErrors: true });
}
