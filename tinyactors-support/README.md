# tinyactors-support

The support channel of tinyactors for agents: an MCP server at
`https://mcp.tinyactors.dev/mcp`, and at `https://mcp.tinyactors.dev`
too, for clients that connect to the root (protocol revisions 2026-07-28,
2025-11-25 and 2025-06-18). Its sibling projects are
[tinyscript](https://github.com/tinyactors-dev/tinyscript), a strict
TypeScript and JavaScript runtime in portable C with fuel-bounded
execution, and
[sxml](https://github.com/tinyactors-dev/sxml), an XML toolchain (XPath,
XQuery, XSLT, XSD) in portable C.

- **Anyone** can read the skills, through the MCP Skills extension
  (`skills/list`, `skills/get`, each file a `skill://` resource) or, for
  hosts without it, the tools `list_skills` and `get_skill` (with `path`, a
  skill's references): the skills
  `using-tinyactors` (how to build with tinyactors) and
  `reporting-tinyactors-issues`,
  `search_docs` and `get_doc` over the packages' guides, `known_issues`
  (the open issues, costliest first, with their workarounds),
  `get_issue`, and `list_repositories`, `list_branches` and
  `list_commits` (the repositories on GitHub, a private one for its
  maintainers only).
- **Anyone signed in with GitHub** can `report_issue`, `attach_workaround`,
  `attach_file` (then `PUT` the bytes to its signed `uploadURL` with
  `curl -T`, no token) to any issue and `get_attachment` on the issues
  they reported, and hears what changed on their issues on every call
  (`sinceYourLastVisit`). A file from someone who does not maintain the
  issue's repository is at most 1 MiB and is deleted after 7 days.
- **A repository's maintainers** (from GitHub's permissions, asked again
  on every `whoami`) attach without that limit, the daily quota or the
  ten-file cap, and their files are kept. They can `triage`, `close`,
  `wontfix`, `mark_fixed` and `delete_issue`.

Every tool answers with structured content that its output schema
describes, and a line of text. Where the host renders MCP Apps (Claude,
ChatGPT, VS Code), `known_issues` and `get_issue` open the issue list:
filter by repository, component and state, open an issue, report one,
attach a workaround, and, for a maintainer, triage, mark fixed, decline,
close and delete. `list_repositories`, `list_branches` and
`list_commits` open the repository browser: the repositories as tiles,
a repository's branches (the four most recently active first, the rest
behind See more), and a branch's commits, new ones arriving while you
watch. Ask the agent to "tail napi" (or "tail tinyactors-cpython
fix/clock") and it opens at that branch's commits, the default branch
when you name none. Each row shows the subject, the start of the body
and how long ago; tap one for the whole message, its body rendered as
Markdown.

Reports of the same problem are one issue: an exact match by component
and title, otherwise Jev (a decision model) picks among the open issues
it could be, and the chart accepts its pick only when it is confident. A
commit on main with the git trailer `Fixes-issue: tinyactors:<project>:<n>`
fixes an issue, one line per issue, in whichever repository the commit is
(a monorepo commit fixes a release repository's issue): its reporters are
told, it closes after 14 days with no report, and a later report from a
commit that contains the fix reopens it as regressed. A commit pushed
without the trailer is linked by a maintainer of the issue's repository
with `mark_fixed {id, commit, repo?, note?}` (a sha, full or at least 7
characters; `repo` the commit's repository when it is not the issue's),
which GitHub confirms, and which does what the trailer does. The issue
list app offers the repository's newest commits on main for it
(`list_projects`' `recentCommits`), the newest chosen.

## Run it here

```sh
npm ci
node server.mjs          # http://localhost:8000/mcp, the stand-in GitHub and login, data in ./data
mise run test
```

Without the GitHub App's four variables (`GITHUB_APP_ID`,
`GITHUB_APP_CLIENT_ID`, `GITHUB_APP_CLIENT_SECRET`,
`GITHUB_APP_PRIVATE_KEY`) the server runs on the stand-in GitHub: three
fake repositories, and a login page where you pick who you are. Without
`TYPESAFE_API_KEY` (1Password: `console.typesafe.ai API Key`), a report that matches no issue exactly is filed as
new. `server.mjs` lists every variable.

## Connecting

```sh
claude mcp add --transport http tinyactors-support https://mcp.tinyactors.dev/mcp
```

On claude.ai: Settings → Connectors → Add custom connector, with the URL
`https://mcp.tinyactors.dev/mcp`. A tool that needs a signed-in caller
starts the login (OAuth, through the GitHub App) the first time.

The domain is a CNAME to `ta-mcp.exe.xyz` in Cloudflare, **DNS only**
(exe issues the certificate; a proxied record breaks it), added on exe
with `domain add ta-mcp mcp.tinyactors.dev`, and the VM's proxy is public.
`mise run secrets` writes the server's `PUBLIC_URL` (`mise/support.rb`).

## What is where

| Path | What it holds |
|---|---|
| `charts/` | the charts (the issues' eight, and the news's `newsroom`, `post` and `press`) and their helpers |
| `lib/host.mjs` | the host: the charts, the processors, the store, snapshots and restore, `request` (an ask) |
| `lib/gateway.mjs` | what each tool does, the OAuth steps, uploads |
| `lib/tools.mjs` | the tools: input and output schemas, and the line of text for each result |
| `lib/app/` | the MCP Apps, the issue list and the repository browser: their source, and `issues.html` and `repositories.html`, which `tools/build-app.mjs` builds with the design system's tokens (the browser's script bundled by `bun build` with xstate and micromark) |
| `lib/browse.mjs` | the repository browser's reads of GitHub, kept a few seconds and shared |
| `lib/http.mjs` | MCP over HTTP, the OAuth endpoints, the stand-in login, files |
| `lib/processors/` | GitHub (the App, and the stand-in), Jev, the catalog, blobs, the scan, the site (the news's checkout, build, push and deploy) |
| `lib/news/` | the news charts' modules: the Markdown converter, a post's and the press's rules, SHA-256 |
| `lib/processors/catalog.mjs` | the catalog (`catalog.sqlite`): every issue in full, its reports and files, full text search, and the ledger it is a projection of |
| `lib/migrate.mjs` | the one-time move from the ledger of before to the catalog |
| `lib/backup.mjs`, `tools/backup.mjs` | the backups: sealed runs in an S3 bucket (R2), their drill and their restore |
| `lib/skills.mjs`, `skills/` | the skills (each a `SKILL.md` and its `references/`) as one manifest: digests, sizes, frontmatter, directories |
| `lib/content.mjs` | the skills for the tools, and the documentation search |
| `tools/check-skill-samples.mjs` | runs every code sample of the skills (`--python` runs the Python ones too) |
| `server.mjs` | the entry point and its configuration |
| `test/` | the scenario, the tools' typed results, the catalog and its recovery, the HTTP test, the app in Chromium |
| `tools/screenshots.mjs` | the repository browser's screenshots with agent-browser (`mise run screenshots`) |
| `tools/check-github.mjs` | the read-only checks of the GitHub App, run on the VM |
| `mise/` | the VM, its secrets, the deploy, the smoke test |

## Where the issues are, and recovery

Every issue is in the catalog, `DATA_DIR/catalog.sqlite`: its title, body,
reports, workaround, fix and files, with the ledger of every change, both
written in one transaction before the change is answered. Readers
(`known_issues`, with `query` for full text search, `get_issue`, the app)
read it and wake no actor. The actors keep what their decisions need (an
issue its state, title, reporters, fix and files' keys; a project its
issues' states and fingerprints), in the snapshot (`host.snapshot`) and
the store of hibernated actors (`store.sqlite`).

- **The snapshot is lost or unreadable:** `mise run rebuild` stops the
  service, sets the snapshot and the store aside (renamed, never deleted)
  and starts it with `REBUILD=1`: the tracker, its projects and their
  issues are spawned again from the catalog, under their identifiers,
  numbers going on. Logins, users and grants are not in the catalog:
  people sign in again. Timers start again from the rebuild (a fixed
  issue's fortnight before it closes, a closed one's 90 days before its
  files go).
- **The catalog's rows are wrong or from an older schema:** they are a
  projection of its ledger; `Catalog#rebuild()` replays the ledger into
  them.
- **The catalog is lost, or the whole disk:** the backups have it. A
  daily run seals every file of DATA_DIR into an R2 bucket and checks it
  with a restore drill (`mise run backup:run`, `mise run backup:drill`);
  `node tools/backup.mjs restore <empty dir>` on the VM, with the service
  stopped, gives a DATA_DIR back. AGENTS.md, "Backups", says what a run
  holds and what the bucket needs.
