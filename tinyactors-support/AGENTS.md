# AGENTS.md: tinyactors-support

The support channel of tinyactors for agents, served at
`mcp.tinyactors.dev` (a CNAME to `ta-mcp.exe.xyz`, DNS only, exe's
certificate; the VM's proxy is public) from the exe VM `ta-mcp`. Anyone reads skills, docs and known issues with their
workarounds; anyone signed in with GitHub reports issues, attaches
workarounds and files, and hears back when an issue is fixed. The root
`AGENTS.md` applies too.

## Layers

- **The charts decide** (`charts/`): which repositories and components are
  valid (pulled from GitHub), which reports are the same issue, when an
  issue is fixed or came back, who may triage, attach or read an
  attachment, what a login and a grant are. They make no I/O and read no
  clock: time is delayed sends, and an event's `at` comes from the gateway.
- **The I/O processors only do I/O** (`lib/processors/`): `github` (the
  App's REST client, or `FakeGitHub`), `catalog` (SQLite: the issues and
  their ledger), `blobs` (the VM's
  disk), `scan`, `decide` (Jev, through TypeSafe's API, or unavailable), `spawn`
  (the package's `Spawner`). Every processor has a stand-in the tests use.
- **The gateway says who the caller is** (`lib/gateway.mjs`): it makes the
  secrets and hands actors only their hashes, asks the grant and the user
  who a token stands for, and passes the caller to the charts, which trust
  it.
- **The server is transport** (`lib/http.mjs`): MCP over Streamable HTTP,
  stateless; the OAuth authorization server; uploads and signed downloads.

## Protocol revisions and addresses

The maintainer, 2026-11-29: serve MCP at `/` as well as `/mcp`, on the
SDK's 2.x line, so clients of revision 2026-07-28 connect (Codex posts to
the root; 2026-07-28 clients got `Unsupported protocol version` from SDK
1.32.2).

- **The SDK:** `@modelcontextprotocol/server` 2.4.0 and
  `@modelcontextprotocol/node` 2.1.2 (both 2026-10-23), zod 4.6.7
  (2026-10-12), pinned exactly.
- **Both eras, one server:** a request is routed with the SDK's
  `isLegacyRequest`. A 2026-07-28 request (its revision, client info and
  capabilities in `params._meta`; the `MCP-Protocol-Version`, `Mcp-Method`
  and, for a call or a read, `Mcp-Name` headers; `server/discover`) goes
  to `createMcpHandler` with `legacy: 'reject'`; a 2025 request
  (`initialize`, 2025-11-25, 2025-06-18 and older) to a
  `NodeStreamableHTTPServerTransport` with `enableJsonResponse`, as
  before, so 2025 clients get the same JSON answers. Both build the same
  `Server` (`mcpServer(caller)`). `server/discover` lists 2026-07-28 only:
  the SDK lists modern revisions there, and 2025 clients use `initialize`.
- **Before either:** the token and the caller are checked by hand, so a
  tool that needs a login is a 401 on every revision; the caller reaches a
  2026-07-28 server through `authInfo.extra`, which the handler passes
  through untouched.
- **Addresses:** a POST to `/`, or a GET or DELETE asking for an event
  stream or sending JSON, is MCP; a browser's GET `/` is the page. Each
  address is its own protected resource (RFC 9728): the root's metadata at
  `/.well-known/oauth-protected-resource` names `https://mcp.tinyactors.dev`,
  and `/mcp`'s at `/.well-known/oauth-protected-resource/mcp` names
  `https://mcp.tinyactors.dev/mcp` (section 3.1 forms the URL from the
  resource's path; section 3.3 requires the document to name the resource
  it was formed from); each 401 names its own. `/authorize` takes either
  resource (a trailing slash ignored), and a token for either works at
  both: grants are not bound to a resource.
- **Errors:** `resources/read` of an unknown URI is `-32602` with the URI
  in `data`, on every revision: 2026-07-28 requires it, and the SDK maps
  `-32002` to it on the 2025 revisions too.
- **Tests:** `test/revisions.test.mjs`, each revision at both addresses:
  discovery, `tools/list` (every output schema), a call, the 401 and its
  metadata, `skills/list`, a signed-in call, the OAuth flow for each
  resource; `test/skills.test.mjs` runs on 2026-07-28 and 2025-11-25.

## Skills over MCP

Decided by the maintainer (2026-11-27): implement the MCP Skills extension,
and keep the tools for hosts without it.

- **The extension** is `io.modelcontextprotocol/skills`, Beta
  ([specification](https://github.com/modelcontextprotocol/ext-skills/blob/main/specification/beta/skills.mdx),
  SEP-2640, written against base revision 2026-07-28). The server declares
  it in its capabilities (`extensions:
  {"io.modelcontextprotocol/skills": {"directoryRead": true}}`, beside
  `resources`), which a 2026-07-28 client reads from `server/discover` and
  a 2025 client from `initialize`. `skills/list`, `skills/get` and
  `resources/directory/read` are custom request handlers of the SDK's
  low-level `Server` (`lib/http.mjs`), not the SDK's `SkillsExtension`
  (`@modelcontextprotocol/server/ext/skills`, 2.4.0): that one attaches to
  an `McpServer`, lists skills through a resource template and builds its
  own catalog (its own MIME types, cursors and messages), so its listings
  would differ from what `list_skills` and `get_skill` serve from the one
  manifest.
- **One manifest** (`lib/skills.mjs`), read once at startup: every file
  of each skill with its `sha256:` digest and size, SKILL.md's
  frontmatter, and the directory tree. The methods, `resources/list` and
  `resources/read`, and the tools `list_skills` and `get_skill` all serve
  from it, so a digest a host checks is the digest of the bytes every path
  gives. A skill is `skill://<name>/SKILL.md`; its files
  `skill://<name>/<path>`; its root and subdirectories are
  `inode/directory` resources. The frontmatter reader takes flat `key:
  value` lines and refuses anything else at startup, rather than serve a
  frontmatter that differs from the file's. Listings and entries carry
  `ttlMs` (an hour: skills change with a deploy) and `cacheScope:
  "public"` (no skill depends on who asks).
- **Hosts:** the [client matrix](https://modelcontextprotocol.io/extensions/client-matrix)
  (read 2026-11-27) lists the extension in Claude (web), Claude Code,
  VS Code GitHub Copilot and others, not in Claude Desktop; the tools
  serve the rest.
- **Roles** (the maintainer, 2026-11-28): a user's `maintainerOf` comes
  from GitHub's permission of each of the installation's repositories,
  asked every ten minutes and again before every `whoami` answers (it
  waits at most 8 s, then answers with the roles it has). The client lists
  the repositories first when it has none (after a restart), logs each
  failed request with its status and repository and each answer's roles,
  and answers `github.unavailable` when every request failed, so the user
  keeps the roles it had.
- **Attachments** (the maintainer, 2026-11-28): anyone signed in may
  attach to any issue; who may download is unchanged (its reporters and
  maintainers). From someone who does not maintain the issue's repository:
  at most 1,048,576 bytes a file, ten files an issue, the daily quota, and
  the file is deleted after 7 days (`attachment.expire`, a delayed send in
  the issue chart: `blob.delete`, and the catalog's `expired` record
  removes its entry; a rebuild sends it again from `expires`). From a
  maintainer of it: only the kinds' maximums, no quota, no cap, no expiry
  (`expires` null).
- **Uploads are signed links:** `attach_file` answers an `uploadURL` signed
  with the key, the declared size and SHA-256 and an expiry (the slot's,
  15 minutes); the `PUT` needs no `Authorization` (agents never see their
  access token), and the size, hash and scan are checked as before.
- **Tests:** `test/skills.test.mjs` checks every result against the
  extension's own JSON Schema (`test/fixtures/ext-skills-beta-schema.json`,
  `schema/beta/schema.json` at ext-skills `ba23984a`) and the rules a
  schema cannot: digests and sizes against the bytes `resources/read`
  gives, frontmatter against the file, names against URIs, atomic pages,
  `-32602` for what is not a skill or a directory, and the tools agreeing
  with the methods.

## MCP tools and the app

The maintainer's rules (2026-11-27), and what they rest on:

- **JSON goes only into structured output.** A result is its
  `structuredContent` and a line or two of text for people
  (`lib/tools.mjs`, `summarize`): what happened, the identifier, what to
  do next; never JSON. A document (`get_doc`, `get_skill`) is its own
  text, whole, so a client that reads only the text can read it (the
  maintainer, 2026-11-27). The MCP specification says a tool that returns structured content
  SHOULD also return its serialized JSON in a text block "for backwards
  compatibility" ([2025-11-25, server/tools, "Structured
  Content"](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#structured-content));
  the rule takes the SHOULD's exception, so a client that reads only
  `content` sees the line, not the data.
- **Every tool has an `outputSchema`**, an object schema (SDK 1.x's
  `ToolSchema` required `type: "object"`; 2.x serves a non-object schema
  to 2025 clients wrapped in `{result}`, so an object keeps every revision's
  `tools/list` the same), and every answer kind conforms: filed, counted,
  fixed, regressed, refused, failed, and an `error` for a call that never
  reached the tracker. The SDK's clients validate `structuredContent`
  against it; `test/stack.mjs` checks every result with the SDK's validator
  (`@modelcontextprotocol/server/validators/ajv`).
- **Data that reads better as a view gets an MCP App**
  ([the extension's specification, 2026-01-26](https://github.com/modelcontextprotocol/ext-apps/blob/main/specification/2026-01-26/apps.mdx);
  `@modelcontextprotocol/ext-apps` 2.0.4, whose wire protocol is that of
  1.x). The issue list is `ui://tinyactors-support/issues`
  (`text/html;profile=mcp-app`), linked from `known_issues` and
  `get_issue` by `_meta.ui.resourceUri`; a host without apps ignores it
  and shows the text. The server marks the tools for every client: it is
  stateless and does not see an `initialize`'s
  `io.modelcontextprotocol/ui` capability when it answers `tools/list`
  (the specification's SHOULD check, which the graceful degradation
  covers).
- **The app** (`lib/app/source/`, built into one file,
  `lib/app/issues.html`, by `tools/build-app.mjs`; `mise run test` fails
  when it is out of date) speaks JSON-RPC over `postMessage` itself:
  `ui/initialize`, then `ui/notifications/initialized`, the host's
  `tool-input` and `tool-result`, `host-context-changed`, and
  `size-changed` from a ResizeObserver. Every operation is a `tools/call`
  of the server's own tools through the host, as the signed-in user; it
  shows a maintainer's actions only to a maintainer of the issue's
  repository (`whoami`, `list_projects`), and the charts refuse them to
  anyone else anyway. It loads nothing (an empty CSP: the host's
  restrictive default, `connect-src 'none'`, no `font-src`), so no font
  is embedded: the tokens' fallback stacks render.
  Its interaction follows an issue tracker's habits (Linear's, not its
  look; the maintainer, 2026-11-27): every issue read once
  (`known_issues`, state `all`) and filtered, searched, grouped (state,
  component, kind, none) and ordered (cost, reports, newest, recently
  updated, title) in the view; filters in a menu, shown as removable
  chips; ids without the leading `tinyactors:`; a side peek beside the
  list when it is wide, over it when narrow; the keyboard (j/k, Enter,
  Esc, x, ⇧-click, /, f, c, ?); multi-select with bulk triage, close
  and decline (on a phone, a select mode from More, where a tap selects);
  optimistic changes, and on a refusal the issue read again
  (`get_issue`) so the view shows the server's state, not its own stale
  copy; one message line under the header, about the last thing done:
  the next action takes a success or a note away, or 4 s do, and an
  error stays until its × or a new action, except while the form it
  came from is open; a kind told from a component (a sans pill with
  its glyph, against a monospace folder tag); on a phone, the filter
  menu in two levels (the properties, then one's values, searchable
  past eight), while a desktop keeps the one panel (the maintainer's
  review of the recorded frames, 2026-11-28); full screen only on the expand control
  (`ui/request-display-mode`). The default view is the open issues,
  grouped by state, ordered by cost; the filter menu's components are
  those of the repositories shown (a repository filter's, else those with
  issues in the list), not every repository's (the maintainer,
  2026-11-27). Its colours are the
  tinyactors design system's tokens, light or dark from the host's
  `theme`, `prefers-color-scheme` when the host gives none; the host's
  style variables are not used.
- **The repository browser** (the user, 2026-12-05: tiles of the
  repositories; a repository's branches, the four most recently active
  first and the rest behind See more; a branch's commits streaming in
  live) is a second app, `ui://tinyactors-support/repositories`
  (`lib/app/source/repositories/` and `repositories.{html,css}`, built
  into `lib/app/repositories.html` by the same tool), linked from `list_repositories`, `list_branches` and
  `list_commits`. Its data is GitHub's, read through the App by the
  gateway (`lib/browse.mjs`, the github processor's `repos.browse`,
  `branches.list` and `commits.list`): no decision, so no chart and no
  actor, as the catalog's reads. A public repository for anyone, a private
  one for a maintainer of it. Branches come from GraphQL (REST gives a
  branch no commit time), the 100 most recently committed. "Live" is the
  app asking `list_commits` again with `since` (its newest sha) every 5 s
  while it is shown, never while hidden; the browser keeps each answer
  (repositories a minute, branches 10 s, commits 3 s) and shares it among
  callers, asks for commits with the last ETag (GitHub's 304 costs no rate
  limit), and after a failure waits the `Retry-After` GitHub gave. A
  commit that arrives is put above the shown ones and marked once; Escape
  goes up a level. "Tail X" (the user, 2026-12-05) is `list_commits`
  with `repo` as a person names it (owner/name, the name, a part only one
  repository has, a GitHub URL; else refused with the names it may see)
  and `branch` optional (the default branch); the server resolves both
  and the app opens at the result's `repo` and `branch`. A commit is
  `subject` and `body` (the message split at its first line); a row, one
  button at least 44 px high, shows the subject whole, the body's first
  paragraph in two lines and a relative age, no author (the user,
  2026-12-05: "I don't care about the commit author"); a tap shows the
  commit whole, its body as Markdown rendered in the app (every character
  escaped first, links http and https only, opened through the host's
  `ui/open-link`) and its trailers apart (the last paragraph of
  `Key: value` lines, after prose or with hyphenated keys). On a phone
  (600 px and less) the header is a back button, the level you are at
  and a short live state, and the list and a commit run edge to edge.
  **Its source is three layers and a page** (the user, 2026-12-05:
  "bundle xstate and a proper GH markdown renderer ... so we can simulate
  it and don't need chromium"): `machine.js`, the behaviour as an xstate
  5 statechart (the levels, the host's tool input and result, the polls,
  the pause while hidden, the retry when GitHub said), which reads only
  through its `call` actor and keeps time only on xstate's clock;
  `markdown.js`, GitHub's Markdown through micromark and its GFM
  extension (raw HTML escaped, a `javascript:` link dropped, an image a
  link to it); `view.js`, what it draws as HTML strings, trailers as git
  wrote them; and `main.js`, the page: the host's messages as the chart's
  events, the chart's `call` a `tools/call`, the strings on the page.
  `bun build --production` (the bun `mise.toml` pins) bundles them with
  xstate and micromark into the page, about 140 KB. Tests, all in node:
  `test/repositories-machine.test.mjs` (the chart on a `SimulatedClock`
  against the server's tools: the levels, See more, a commit pushed while
  it watches and asked with `since`, "tail napi" from the host's result
  with no call of its own, the input's fallback, hidden and shown,
  GitHub's retry time, a branch refused for good, newer and older),
  `test/repositories-view.test.mjs` (GFM, what is escaped, trailers,
  previews, rows without an author, the header, relative ages, See more),
  `test/browse.test.mjs` (the cache, the ETag, the wait),
  `test/tools.test.mjs` (every answer, visibility, names resolved). How
  it looks is `mise run screenshots` (`tools/screenshots.mjs`): each level
  in both themes on a phone and a desktop, taken with agent-browser (a
  devDependency; its own Chrome, `npx agent-browser install`, or
  `AGENT_BROWSER_EXECUTABLE_PATH`), outside `mise run test`.
- **Hosts:** Claude (claude.ai and the desktop app) renders MCP Apps for a
  custom connector backed by a remote server
  ([Get started with MCP Apps](https://claude.com/docs/connectors/building/mcp-apps/getting-started)),
  as do ChatGPT, VS Code and Goose (the extension's README). Claude Code's
  terminal shows the text (unverified: no page says it renders apps).

## Rules

- **Actors:** `tracker` → `project.<repoID>` → `issue.<repoID>.<n>` →
  `upload.<repoID>.<n>.<k>`; `auth` → `login.<state>`, `user.<githubID>` →
  `grant.<id>`. A collection actor alone spawns its children's names,
  through the Spawner, and records its spawns in flight. Long-lived actors
  never end; `login` and `upload` do.
- **Charts on the `"node"` datamodel** (`@tinyactors/node` 0.5.0), compiled
  with `warningsAsErrors` (`lib/charts.mjs`): their logic is the host's
  modules (`charts/modules/`, plain functions of their arguments): auth,
  grant and login call `lib.f(...)`, every other chart `<chart>Lib.f(...)`,
  its own helpers and lib's. A module's arguments and result are copies,
  so a helper returns what changed and the chart assigns it; no module is
  named like a `<data>` (the chart is refused at `addImage`); no `Date`
  (the `"node"` datamodel's is the process's clock, not the host's).
- **Identifiers:** an issue is `tinyactors:<project>:<n>`, `<project>`
  the slug the tracker gave the repository when it first saw it, for good.
  A commit fixes one with the trailer `Fixes-issue: <identifier>`; a
  maintainer links one pushed without it with `mark_fixed`, which the
  issue turns into the trailer's `fixed` event once GitHub confirms the
  commit (`commit.get`), so both have one effect. The ledger's `fixed`
  record says how (`link`: `trailer` or `manual`, `by`, `note`) and keeps
  the commit's repository as `fixRepoID`, apart from the issue's.
  `mark_fixed`'s commit stays required (the maintainer, 2026-12-02); the
  app's "Mark fixed…" form chooses it from `list_projects`'
  `recentCommits` (each repository's newest ten on main, the newest
  chosen), so linking is usually one click, and "Another commit…" takes a
  sha typed by hand.
- **Durability: the catalog is the truth** (the maintainer, 2026-11-29;
  the `using-tinyactors` skill, principles 1 to 3). `catalog.sqlite`
  holds every issue, report and project and the ledger of every change,
  `clients.sqlite` the OAuth clients, `files/` the attachments' bytes,
  and every issue actor is spawned again from the catalog ("The catalog",
  "Recovery"). The snapshot (`DATA_DIR/host.snapshot`, a few seconds
  after each change and at SIGTERM) and the store of hibernated actors
  (`store.sqlite`, whose deletes wait for the next snapshot) carry the
  actors over a restart of the same build only: a new build of
  `@tinyactors/node` refuses both, so a deploy that upgrades the package
  starts with `mise run rebuild`. Nothing may be in the snapshot alone.
  A crash restores the last snapshot, which may lack the last seconds'
  saves; after a restore the newsroom is told `restored` and each post
  takes its catalog row again (`news.reconcile`), so a save that was
  answered is never lost.
  **Open:** users, grants and logins still are (a rebuild signs everyone
  out); once they are rows in a database, the rebuild is the only start,
  and the snapshot and the store leave the backups.
- **Tests:** `mise run test`: `test/scenario.test.mjs` (every behaviour
  through the gateway, a SimulatedClock, the stand-ins),
  `test/tools.test.mjs` (every tool's answer kinds, the maintainer's
  actions in every state, deleting), `test/http.test.mjs` (the server
  over HTTP), `test/app.test.mjs` (the issue list in Chromium under a
  fake host) and `test/skills.test.mjs` (every Skills result against the
  extension's own JSON Schema, `test/fixtures/ext-skills-beta-schema.json`,
  `schema/beta/schema.json` at ext-skills `ba23984a`, and the rules a
  schema cannot: digests and sizes against the bytes `resources/read`
  gives, frontmatter against the file, names against URIs, atomic pages,
  `-32602` for what is not a skill or a directory, and the tools agreeing
  with the methods). Every tool result a test sees is checked against its
  output schema and its text (`test/stack.mjs`, `checked`). A new
  behaviour gets a step in one of them.
- **Deploying:** `mise run vm` (once), `mise run secrets`, `mise run
  deploy`, `mise run smoke`. The proxy stays private and no domain is
  added until the maintainer says so.

## News

The sites' news is written in Obsidian and published here
([ADR 0023](../docs/adr/0023-news-published-from-obsidian.md)). A post is
a Markdown note, its language `website/docs/news-markdown.md`; the
server turns it into the site's XML and publishes it.

- **Sites.** Every site of the website kit with news is in `SITES`
  (`lib/news/post.mjs`: its origin and directory; the plugin's
  `obsidian/src/core.js` has the origins, and a test holds them equal).
  A post's key is its slug on tinyactors.dev and `<site>.<slug>` on any
  other (`tinyscript.first-release`); a slug has no dot. In the vault,
  `News/<site>/` holds a site's notes. The `site` processor builds each
  site a post touches and deploys each site the commit changed.

- **Three charts on the `"ecmascript"` datamodel**, their logic in
  modules beside each other in `lib/news/` (a module above the chart's
  directory is not in the image: tinyactors:tinyactors:18):
  - `newsroom`: one actor; refuses whoever is not a maintainer of the
    repository (`maintainerOf`), spawns `post.<slug>` through the
    Spawner, restores the posts from the catalog at its start;
  - `post.<slug>`: the draft and its images (blob keys), the revision (a
    SHA-256 of the Markdown, `sha256.mjs`), the published revision and
    the sections' ids; every change is a ledger entry (`news:<slug>`,
    the catalog's `news` table) before it is answered;
  - `press`: one build at a time, the requests that come meanwhile
    folded into the next (`press.mjs`), each step retried with a backoff
    and given 30 minutes; it tells each post the outcome.
- **`markdown.mjs` is the converter**: total and deterministic, every
  problem at once with its line, the website's example byte for byte
  (`test/markdown.test.mjs`, `test/fixtures/news/`).
- **The `site` processor** (`lib/processors/site.mjs`, `FakeSite` in
  the tests) is the I/O: a checkout of the repository (`SITE_CHECKOUT`,
  cloned when absent) reset to `origin/main` before each build, the
  files written, `mise run build` in `website/`, a commit whose author is
  the writer and whose committer is tinyactors-support, a push with the
  App's installation token (an `http.extraHeader`, never in a URL), one
  rebase when main moved, `mise run deploy` with
  `CLOUDFLARE_API_TOKEN`, and the live page checked.
  `test/site.test.mjs` runs it against a bare repository.
- **The API** is the tools' and HTTP's: `list_news`, `get_news`,
  `preview_news` for anyone (a draft only for a maintainer);
  `save_news`, `upload_news_image` (a signed slot, then a `PUT`, whole
  or in pieces: `&offset=N`, answered with the bytes held, which
  opening the slot again answers too; held in memory by the image until
  the last slot expires),
  `publish_news` (202: the press answers later), `unpublish_news` for
  maintainers; `/api/news[/:slug[/images/:name|/publish|/preview]]`
  likewise (`POST .../images/:name` opens the slot).
- **The Obsidian plugin** (`obsidian/`) signs in as the client
  `/obsidian/client.json`, which the server knows without fetching it;
  `/obsidian/callback` sends the code to `obsidian://tinyactors-news`;
  `/obsidian/latest.json` and `/obsidian/files/<sha256>` serve the
  release that `mise run deploy` builds into `obsidian/dist/`.

## The catalog

Decided by the maintainer (2026-11-28: "make the issue data live in a db
too, the actor holds a subset it needs for decision making, and the full
issue catalog is in one DB so we can use sqlite3 full text search").

- **One database, one transaction.** `catalog.sqlite` holds the ledger
  (every change, with the wall clock's time) and the catalog's rows
  (`issues`, `reports`, `attachments`, `projects`, and `issues_fts`, FTS5
  over title, body and workaround with porter stemming). `commits` is no
  projection: each repository's newest ten on main, a copy of GitHub's
  that every project pull replaces (`catalog.commits`; `commits.since`
  answers them whatever the last pull saw, so a deploy fills them at each
  project's next pull, within ten minutes). The `catalog`
  processor appends a change and applies it in one `BEGIN IMMEDIATE`
  transaction, and the issue answers only at `ledger.written`, so a
  reader never sees an answer the catalog does not hold, and the rows are
  a projection of the ledger (`rebuild()` replays it). Considered: the
  ledger and the catalog as two files (two writes that can disagree).
- **What an actor keeps** is what it decides with. An issue: its state,
  title (for its reporters' news), count (for answers), reporters (whom to
  tell, who may attach and download), reason, fix (the compare), files'
  keys (signing, the purge) and `purged`. A project: its next number, its
  issues' states and fingerprints, the deleted numbers, and the last ten
  issues it filed (`fresh`: candidates the catalog may not have yet, as
  the issue writes its filing a moment after the spawn). The tracker:
  its inventory, which it also writes to the catalog after each pull.
- **Reads wake no actor:** `known_issues` (with `query`, full text,
  best match first by bm25: an additive input, 2026-11-28), `get_issue`
  (who may see what is the gateway's: anyone the issue, a signed-in
  caller its occurrences, its reporters and maintainers its files'
  descriptions), the repositories' names, a counted report's workaround
  and an attachment's description. The app keeps filtering the list it
  loads in the view (its search is the list's text, as before; the server
  search is the tool's).
- **The decision model's candidates** come from the catalog
  (`catalog.candidates`: the report's words, quoted, OR-ed, against the
  repository's open issues, ordered by bm25 with the report's component
  counting twice, twenty at most), merged with `fresh`; the chart still
  decides what the model's answer means.
- **Recovery** (`REBUILD=1`, `mise run rebuild`): after a package
  upgrade, or with the snapshot lost or unreadable, the snapshot and the
  store are set aside and the tracker loads its inventory from the catalog and spawns its projects
  under their slugs, and each project loads its issues and spawns them
  with `restored`, each in the state the catalog gives, writing nothing.
  Users, grants and logins are not in it: people sign in again. Rebuilt
  timers (autoclose, purge) start from the rebuild.
- **The migration** (`lib/migrate.mjs`), on the first start with a
  catalog: the host is restored on the old charts, the old issue actors'
  variables are read (`actor.context`), the old `ledger.sqlite` is
  replayed with its times, each issue gets one `migrated` record of what
  its actor held (what the old ledger lacked: a report's minutes and
  reporter, the files), an issue the old ledger filed and no actor held is
  recorded as deleted, and only then do the actors move to the new charts
  (`support.upgrade()`). Once: the catalog's `meta.migrated` mark; the old
  file is renamed `ledger.sqlite.imported`. The `ledger` processor type
  stays an alias of `catalog` for any actor left on an older chart.

## Backups

Decided by the maintainer (2026-11-28: "Look at what granary does for
backups, copy the smallest relevant bit that works from there").

- **What is copied from granary** (`/home/user/tinyactors-dev/granary`):
  `VACUUM INTO` on its own connection, then `PRAGMA integrity_check` and
  the tables' row counts (`src/lib/ops/io/snapshot.worker.ts`); zstd,
  then AES-256-GCM with authenticated data naming the run and the object
  (`src/lib/ops/backups/seal.ts`'s chunk AAD); the raw and sealed sha256
  and sizes in the manifest; the manifest written last with
  `If-None-Match: *` as the run's commit, a 412 meaning committed already
  (`stores.ts`); a restore drill that verifies, decrypts and checks every
  database's integrity and row counts (`restore.ts`). Left out: the key
  hierarchy (a data key per run wrapped by a key encryption key, and
  rotation; here one `BACKUP_KEY`), chunked streaming (the data is a few
  megabytes), the retention planner (the newest 14 runs stay), Bun's S3
  client (Node has none: `lib/backup.mjs` signs with AWS Signature Version
  4, checked against AWS's GET Object example).
- **What a run holds:** `catalog.sqlite`, `clients.sqlite`, `store.sqlite`
  with `host.snapshot` (read before and after the store's copy, retried if
  it changed: the server deletes blobs right after a snapshot),
  `file-secret`, `files/`. One object per file, `backups/<run>/NNNN.bin`,
  and `backups/<run>/manifest.json` (names, sizes, hashes, row counts; no
  content).
- **Where:** a Cloudflare R2 bucket over its S3 API (path-style,
  `https://<account>.r2.cloudflarestorage.com`, region `auto`), an R2 API
  token with Object Read & Write on that bucket only: its S3 access key id
  is the token's id, its secret the SHA-256 of the token's value (granary's
  ADR 0095). The vault item `tinyactors-support backups` holds `endpoint`,
  `bucket`, `access-key-id`, `secret-access-key` and `backup-key`
  (`fnox.toml`, `if_missing = "ignore"` until it exists).
- **When: a systemd timer, not a chart** (`tinyactors-support-backup.timer`,
  daily at 03:17 UTC with up to 20 minutes' random delay, `Persistent`):
  a backup has no domain decision in it, it must run when the server is
  down or wedged (a chart's delayed send runs only inside a running host),
  and its failure belongs to the machine's journal, not to the actors.
  `mise run secrets` installs it and enables it only when every backup
  field is there; `mise run backup:run` and `mise run backup:drill` run it
  now. A restore is `node tools/backup.mjs restore <empty dir> [run]`, with
  the service stopped, the directory then made DATA_DIR.
- **Tests:** `test/backup.test.mjs`: the signature against AWS's example,
  a run and its drill against a stand-in S3 bucket (`test/s3.mjs`, which
  checks each request's signature), a host started from a restore, and
  the refusals (another key, an object swapped or damaged, a second
  commit of a run, a request signed with the wrong secret), and pruning.

### Verify readings

With `VERIFY_SNAPSHOT_URL` set to the private `/live/snapshots` queue on
the same origin as `OTLP_TRACES_URL`, Support polls for actor IDs and
answers with current state names and the fields selected in
`lib/verify-snapshots.mjs`. Keep this list explicit. Omit private project
names, authentication data, drafts, uploads and user content. The worker
opens no listener and accepts no actor commands.
