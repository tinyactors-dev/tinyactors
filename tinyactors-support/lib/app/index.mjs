// The MCP Apps (io.modelcontextprotocol/ui): each one HTML file, built by
// tools/build-app.mjs from lib/app/source/ and the design system's tokens.
// The issue list is the resource ui://tinyactors-support/issues, the
// repository browser ui://tinyactors-support/repositories.
import { readFileSync } from 'node:fs';

// each loads nothing from anywhere (an empty CSP: the host's restrictive
// default), and asks for the host's border around it
const app = (file) => ({
  mimeType: 'text/html;profile=mcp-app',
  html: readFileSync(new URL(`./${file}`, import.meta.url), 'utf8'),
  meta: { ui: { prefersBorder: true, csp: {} } },
});

export const APP = app('issues.html');
export const REPOSITORIES_APP = app('repositories.html');
