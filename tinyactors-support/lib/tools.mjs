// The MCP tools: each one's input schema, output schema and the line of
// text that goes with its result.
//
// The rules (the maintainer, 2026-11-27):
// - JSON goes only into structured output (`structuredContent`), never into
//   the text content.
// - Every tool has an output schema, so a model writing code against the
//   tools (code mode) gets typed results. Every answer conforms, refusals
//   and errors included (test/tools.test.mjs).
// - The text is short and says only what matters: what happened, the
//   identifier, what to do next.
// - Data that reads better as a view than as text gets an MCP App: the
//   issues (known_issues, get_issue) open the issue list (lib/app/), and the
//   repositories, branches and commits (list_repositories, list_branches,
//   list_commits) the repository browser.

export const APP_URI = 'ui://tinyactors-support/issues';
export const REPOSITORIES_URI = 'ui://tinyactors-support/repositories';

const text = (description) => ({ type: 'string', description });
const number = (description) => ({ type: 'number', description });
const boolean = (description) => ({ type: 'boolean', description });
const object = (properties, required = []) => ({ type: 'object', properties, required, additionalProperties: false });
const array = (items, description) => ({ type: 'array', items, description });
const nullable = (schema) => ({ ...schema, type: [schema.type, 'null'].flat() });
const issueID = text('the issue, tinyactors:<project>:<n>');
const KINDS = ['docs', 'error', 'tooling', 'api', 'environment'];
const STATES = ['new', 'triaged', 'regressed', 'fixed', 'closed', 'wontfix'];

// --- output schemas ---------------------------------------------------------

// What every answer may carry: an error (an unknown tool, an identifier
// that is not one) and, for a signed-in caller, the news since their last
// call: their issues that were fixed, regressed or got a workaround or a file.
const news = object({
  id: issueID, repo: text('its repository, owner/name'), n: number('its number in the project'),
  title: text('its title'), state: text('what happened: fixed, regressed, workaround, attachment, attachment rejected'),
  sha: text('the commit, for fixed and regressed'), text: text('the workaround'),
  file: text('the attachment\'s name'), by: text('who attached it'), reason: text('why an attachment was rejected'),
});
const common = {
  error: text('set when the call failed before reaching the tracker: an unknown tool, an identifier that is not one'),
  sinceYourLastVisit: array(news, 'what changed for you since your last call (signed in only)'),
};
const output = (properties, answers) => ({
  type: 'object',
  properties: { ...(answers ? { answer: { type: 'string', enum: answers, description: 'what happened' } } : {}),
                ...properties, ...common },
  additionalProperties: false,
});
const reference = object({ id: issueID, repo: text('owner/name'), n: number('its number'), title: text('its title'),
                           p: number('the decision model\'s probability that it is the same problem') });
const workaround = object({ text: text('the workaround'), by: text('who wrote it') });
const scan = object({ verdict: text('ok, redacted or refused'), redactions: number('secrets taken out of a log'),
                      summary: nullable(text('what the check saw: an archive\'s entries, a snapshot\'s summary')) });
const summary = object({
  id: issueID, repo: text('owner/name'), n: number('its number'), title: text('its title'),
  excerpt: text('the start of its first report'), component: text('its top-level directory'),
  kind: { type: 'string', enum: KINDS }, state: { type: 'string', enum: STATES },
  count: number('how many reports'), minutes: number('the minutes it cost, all reports together'),
  workaround: nullable(text('the workaround')), fix: nullable(text('the fixing commit')),
  possibleDuplicateOf: nullable(reference), attachments: number('how many files'),
  filed: nullable(text('when it was filed (ISO 8601); null for an issue older than these fields, until its next change')),
  updated: nullable(text('when it last changed (ISO 8601); null as filed')),
});
const refusal = { reason: text('why it was refused'), valid: array({ type: 'string' }, 'what would be accepted') };

// A news post (lib/news/): its draft as the newsroom checked it.
const line = object({ line: number('the line of the Markdown (0: the post as a whole)'), message: text('what to fix') });
const NEWS_STATES = ['draft', 'publishing', 'published', 'failed', 'unpublishing'];
const card = {
  title: text('the card\'s title'), description: text('the card\'s description'),
  image: nullable(object({ name: text('the image'), url: text('where the site serves it') })),
  url: text('the post on tinyactors.dev'), ok: boolean('whether a search result and a share card show it whole'),
  fix: array({ type: 'string' }, 'what to fix for that, each a sentence'),
};
const postFields = {
  slug: text('the post: its slug on tinyactors.dev (/news/<slug>/), <site>.<slug> on another site (tinyscript.<slug>)'), title: text('its title'), description: text('its description'),
  state: { type: 'string', enum: NEWS_STATES, description: 'draft, publishing, published, failed or unpublishing' },
  revision: text('the draft\'s revision: the hash of its Markdown and images; publish_news names it'),
  publishedRevision: nullable(text('the revision on the site, null when none is')),
  published: nullable(text('the day it was first published (YYYY-MM-DD)')),
  updated: nullable(text('when it last changed (ISO 8601)')),
  url: text('the post on tinyactors.dev'),
  problems: array(line, 'what keeps the draft from being published, each with its line'),
  preview: nullable(object(card)),
  images: array(object({ name: text('the image, as the Markdown names it'), sha256: text('its SHA-256'), size: number('bytes'),
                         type: text('image/png, image/jpeg, image/webp or image/svg+xml') }), 'its uploaded images'),
  failure: nullable(object({ stage: text('where the last build failed: convert, build, push, deploy, verify, ...'),
                             problems: array(object({ line: number('the line, 0 when none'), message: text('what failed'),
                                                      slug: text('the post it is about') }), 'what the build said'),
                             commit: nullable(text('the commit, once there was one')) })),
  waiting: nullable(object({ message: text("publishing (or unpublishing) and the site hasn't confirmed it yet: the press keeps trying"),
                             problem: nullable(object({ line: number('0'), message: text('why: what failed last') })),
                             commit: nullable(text('the commit on main, once there is one')) })),
  markdown: text('the draft, Markdown with its front matter (maintainers only)'),
};
const listed = object({ slug: postFields.slug, title: postFields.title, description: postFields.description, state: postFields.state,
                        published: postFields.published, updated: postFields.updated, url: postFields.url,
                        revision: postFields.revision, publishedRevision: postFields.publishedRevision });
const newsRefusal = { reason: text('why it was refused'), problems: array(line, 'the draft\'s problems, for a refused publish') };

// The repository browser (lib/browse.mjs): GitHub's, read through the App.
const commit = object({ sha: text('the full sha'), subject: text('its message\'s first line'),
                        body: text('the rest of its message, Markdown as written (trailers included); empty when none'), author: nullable(text('its author\'s login, or name')),
                        at: nullable(text('when it was committed (ISO 8601)')), url: text('the commit on GitHub') });
const unanswered = { reason: text('why it was refused, or what failed'), valid: refusal.valid,
                     retryAfter: number('seconds to wait before asking again, when GitHub did not answer') };

const OUTPUT = {
  list_repositories: output({ repositories: array(object({
      repoID: text('its GitHub id'), repo: text('owner/name'), description: nullable(text('its description on GitHub')),
      private: boolean('private on GitHub: shown to its maintainers only'), archived: boolean('archived on GitHub'),
      defaultBranch: text('its default branch'), pushedAt: nullable(text('when anything was last pushed to it (ISO 8601)')),
      language: nullable(text('its main language')) }), 'the repositories you may see, the most recently pushed first'),
    ...unanswered }, ['failed']),
  list_branches: output({ repo: text('owner/name'), defaultBranch: nullable(text('its default branch')),
    total: number('how many branches it has (the answer holds the 100 most recently committed)'),
    branches: array(object({ name: text('the branch'), sha: nullable(text('its head commit')), message: text('the head commit\'s first line'),
                             author: nullable(text('the head commit\'s author')), at: nullable(text('when the head was committed (ISO 8601)')) }),
                    'its branches, the most recently committed first'),
    ...unanswered }, ['refused', 'failed']),
  list_commits: output({ repo: text('owner/name'), branch: text('the branch'), head: nullable(text('the branch\'s head commit')),
    commits: array(commit, 'its newest commits, newest first (at most 30); with since, only those newer than it'),
    truncated: boolean('since was not among the newest 30 (more came, or the branch was rewritten): commits are the newest, not all that are new'),
    checkedAt: text('when GitHub was last asked (ISO 8601)'), pollAfter: number('seconds before asking again finds anything newer'),
    ...unanswered }, ['refused', 'failed']),
  list_skills: output({ skills: array(object({ name: text('the skill'), description: text('what it is for'),
                                               uri: text('its SKILL.md as a resource, skill://<name>/SKILL.md (the Skills extension\'s skills/get takes it)') }),
                                       'the skills') }),
  get_skill: output({ name: text('the skill'), description: text('what it is for'),
                      path: text('the file: SKILL.md, or one of files'), text: text('the file, Markdown'),
                      uri: text('the file as a resource, skill://<name>/<path>'),
                      digest: text('sha256:<hex> of the file\'s bytes, as the Skills extension\'s manifest gives it'),
                      size: number('the file\'s length in bytes'),
                      files: array({ type: 'string' }, 'its other files, by path, for get_skill with path'),
                      ...refusal }, ['refused']),
  search_docs: output({ hits: array(object({ path: text('its path, for get_doc'), title: text('its title'),
                                             score: number('how well it matched'), excerpt: text('where the words are') }),
                                    'the documents, best first') }),
  get_doc: output({ path: text('its path'), title: text('its title'), text: text('the whole document, Markdown'),
                    ...refusal }, ['refused']),
  list_projects: output({ projects: array(object({ repoID: text('its GitHub id, as whoami\'s maintainerOf lists it'),
                                                   repo: text('owner/name'), slug: text('the <project> of its identifiers'),
                                                   archived: boolean('archived on GitHub: no new reports'),
                                                   components: array({ type: 'string' }, 'its top-level directories'),
                                                   recentCommits: array(object({ sha: text('the full sha'), message: text('its message\'s first line'),
                                                                                 url: text('the commit on GitHub'),
                                                                                 at: nullable(text('when it was committed (ISO 8601)')) }),
                                                                        'its newest commits on main, newest first, at most 10: the commits mark_fixed usually names') }),
                                          'every repository the tracker knows') }),
  known_issues: output({ issues: array(summary, 'the issues, costliest first (reports times minutes), or best match first for a query') }),
  get_issue: output({
    id: issueID, repo: text('owner/name'), n: number('its number'), title: text('its title'),
    state: { type: 'string', enum: STATES }, component: text('its top-level directory'), kind: { type: 'string', enum: KINDS },
    body: text('its first report'), count: number('how many reports'), minutes: number('the minutes it cost'),
    workaround: nullable(workaround),
    fix: nullable(object({ sha: text('the commit'), url: text('the commit on GitHub'), repoID: number('the GitHub id of the repository the commit is in') })),
    filed: nullable(text('when it was filed (ISO 8601); null for an issue older than this field, until its next change')),
    updated: nullable(text('when it last changed (ISO 8601)')),
    occurrences: array(object({ session: nullable(text('the reporter\'s session')), commit: nullable(text('their commit')),
                                at: nullable(text('when (ISO 8601)')), reporter: nullable(text('their login')) }), 'the last 50 reports (signed in only)'),
    attachments: { anyOf: [number('how many files (for anyone but its reporters and maintainers)'),
                            array(object({ upload: text('for get_attachment'), name: text('the file'), type: text('its media type'),
                                           kind: text('screenshot, recording, log, archive or tinyactors'), size: number('bytes'),
                                           by: text('who attached it'), scan,
                                           expires: nullable(text('when it is deleted (ISO 8601): 7 days after a non-maintainer attached it; null: kept')) }),
                                   'its files')] },
    valid: refusal.valid,
    reason: nullable(text('why it was declined, or why the read was refused')),
  }, ['issue', 'refused', 'failed']),
  whoami: output({ login: text('your GitHub login'), maintainerOf: array({ type: 'string' }, 'the repositories you maintain (GitHub ids)'),
                   quota: object({ files: number('attachments left today, to issues of repositories you do not maintain'),
                                   bytes: number('bytes left today, likewise'),
                                   maxFileBytes: number('the largest file you attach to an issue of a repository you do not maintain'),
                                   retentionDays: number('how long such a file is kept') }) }),
  report_issue: output({
    id: issueID, repo: text('owner/name'), n: number('its number'),
    similar: array(reference, 'open issues of the component that share words with it: did you mean'),
    possibleDuplicateOf: nullable(reference),
    count: number('how many reports it has now'), workaround: nullable(workaround),
    matchedBy: nullable(object({ model: text('jev'), confidence: number('how sure') })),
    state: text('closed or wontfix: what it is now'), reason: text('why it was declined, or refused'),
    fix: { anyOf: [nullable(object({ sha: text('the commit'), url: text('on GitHub'), repoID: number('its repository\'s GitHub id') })),
                   text('the fixing commit (regressed)')] },
    sha: text('the fixing commit (fixed)'), checked: boolean('whether your commit was compared with the fix'),
    advice: text('what to do: update your checkout'), commit: text('your commit, which has the fix (regressed)'),
    valid: refusal.valid,
  }, ['filed', 'counted', 'fixed', 'regressed', 'refused', 'failed']),
  attach_workaround: output({ id: issueID, repo: text('owner/name'), ...refusal }, ['noted', 'refused', 'failed']),
  attach_file: output({
    uploadID: text('the slot'), method: text('PUT'), maxBytes: number('the size you declared'),
    expiresIn: number('seconds the slot stays open'), uploadURL: text('where to PUT the bytes: a signed link for this file, no token needed'),
    how: text('the curl command'),
    ...refusal,
  }, ['upload.opened', 'refused', 'failed']),
  get_attachment: output({
    upload: text('the attachment'), name: text('the file'), type: text('its media type'), kind: text('its kind'),
    size: number('bytes'), sha256: text('its SHA-256'), key: text('where it is stored'), by: text('who attached it'),
    byID: number('their GitHub id'), scan, url: text('a signed download link'), expiresIn: number('seconds the link works'),
    expires: nullable(text('when the file is deleted (ISO 8601); null: kept')),
    ...refusal,
  }, ['attachment', 'refused', 'failed']),
  triage: output({ id: issueID, repo: text('owner/name'), ...refusal }, ['triaged', 'refused', 'failed']),
  close: output({ id: issueID, repo: text('owner/name'), ...refusal }, ['closed', 'refused', 'failed']),
  wontfix: output({ id: issueID, repo: text('owner/name'), ...refusal }, ['wontfix', 'refused', 'failed']),
  mark_fixed: output({ id: issueID, repo: text('the issue\'s repository, owner/name'), sha: text('the fixing commit, its full sha'),
    url: text('the commit on GitHub'), commitRepo: text('the repository the commit is in, owner/name'),
    replaced: nullable(text('the fix it replaced, when the issue was fixed already')), ...refusal }, ['fixed', 'refused', 'failed']),
  delete_issue: output({ id: issueID, repo: text('owner/name'), ...refusal }, ['deleted', 'refused', 'failed']),
  list_news: output({ posts: array(listed, 'the posts, the newest change first: published ones, and for a maintainer every draft') }, ['posts']),
  get_news: output({ ...postFields, ...newsRefusal }, ['post', 'refused']),
  save_news: output({ ...postFields, ...newsRefusal }, ['saved', 'refused', 'failed']),
  upload_news_image: output({ slug: text('the post'), name: text('the image, as the Markdown names it'), method: text('PUT'),
    maxBytes: number('the size you declared'), expiresIn: number('seconds the link works'),
    uploadURL: text('where to PUT the bytes: a signed link for this image, no token needed'), how: text('the curl command'),
    received: number('the bytes of this image the server holds from an upload in pieces that stopped: send from there'),
    ...newsRefusal }, ['upload.opened', 'refused', 'failed']),
  publish_news: output({ ...postFields, ...newsRefusal }, ['publishing', 'already.published', 'refused', 'failed']),
  unpublish_news: output({ ...postFields, ...newsRefusal }, ['unpublishing', 'refused', 'failed']),
  preview_news: output({ slug: postFields.slug, revision: postFields.revision, ...card, ...newsRefusal }, ['preview', 'refused']),
};

// --- the tools ------------------------------------------------------------------

const app = { ui: { resourceUri: APP_URI } };
const browser = { ui: { resourceUri: REPOSITORIES_URI } };

export const TOOLS = {
  // anyone
  list_skills: { access: 'anyone', description: 'The skills for working with tinyactors (each also a resource)',
    input: object({}) },
  get_skill: { access: 'anyone', description: "A skill's SKILL.md, or with path one of the files it names (references/...)",
    input: object({ name: text('the skill'), path: text('a file of the skill, as files lists it; SKILL.md when absent') }, ['name']) },
  search_docs: { access: 'anyone', description: 'Search the documentation of tinyactors',
    input: object({ query: text('words to look for') }, ['query']) },
  get_doc: { access: 'anyone', description: 'A document search_docs found, whole', input: object({ path: text('its path, as search_docs gives it') }, ['path']) },
  list_projects: { access: 'anyone', description: 'The repositories issues are filed against, with their components',
    input: object({}) },
  known_issues: { access: 'anyone', meta: app,
    description: 'The open issues, costliest first, with their workarounds: look here before you report. Shows the issue list where the host renders apps.',
    input: object({ repo: text('owner/name, or a project\'s slug; all when absent'), component: text('a top-level directory'),
      state: { type: 'string', enum: ['open', 'all', ...STATES], description: 'open (new, triaged, regressed; the default), all, or one state' },
      query: text('words to search titles, reports and workarounds for (full text, stemmed); the best matches first') }) },
  get_issue: { access: 'anyone', meta: app, description: 'One issue: its state, workaround, fix and attachments',
    input: object({ id: issueID }, ['id']) },
  // the repository browser: public repositories for anyone, a private one for its maintainers
  list_repositories: { access: 'anyone', meta: browser,
    description: 'The repositories of tinyactors on GitHub, the most recently pushed first. Shows the repository browser (repositories, ' +
      'their branches, a branch\'s commits arriving live) where the host renders apps.',
    input: object({}) },
  list_branches: { access: 'anyone', meta: browser, description: 'A repository\'s branches, the most recently committed first',
    input: object({ repo: text('the repository as the person named it: owner/name, the name, or a part of the name only one repository has') }, ['repo']) },
  list_commits: { access: 'anyone', meta: browser,
    description: 'Tail (follow, watch) a repository\'s branch: its newest commits, newest first, with their messages. Where the host renders apps ' +
      'it opens the live view of that branch, new commits arriving as they are pushed: call it for "tail <repo>", "watch <repo>\'s <branch>". ' +
      'Ask again with since (the newest sha you have) for only what came after it; pollAfter says when that can find more',
    input: object({ repo: text('the repository as the person named it: owner/name, the name, or a part of the name only one repository has'),
      branch: text('the branch; the default branch when left out'),
      since: text('a commit sha you have: only newer commits are answered') }, ['repo']) },
  // signed in
  whoami: { access: 'user', description: 'Who you are, and what changed for you since your last call', input: object({}) },
  report_issue: { access: 'user',
    description: 'Report what got in your way with tinyactors. The answer says whether it is new, known (with its workaround), fixed (update), or regressed.',
    input: object({
      repo: text('the repository, owner/name (tinyactors-dev/tinyactors for the monorepo)'),
      component: text('its top-level directory (tinyactors-napi, docs, ...); a refusal lists the valid ones'),
      title: text('what went wrong, in a line'),
      body: text('what you did, what happened, what you expected; the relevant lines of output'),
      kind: { type: 'string', enum: KINDS },
      minutes: number('the minutes it cost you'),
      commit: text('the commit you were on (git rev-parse HEAD)'),
      session: text('a link to your session, if you have one'),
      id: text('an issue it is an occurrence of, tinyactors:<project>:<n>'),
    }, ['repo', 'component', 'title']) },
  attach_workaround: { access: 'user', description: 'Tell the next agent how you got past an issue',
    input: object({ id: issueID, text: text('the workaround') }, ['id', 'text']) },
  attach_file: { access: 'user',
    description: 'Open a slot for a file (a log, screenshot, recording, zip, snapshot) on any issue, then PUT its bytes to the signed uploadURL with curl ' +
      '(no token: the link is for this file only): a tool call cannot carry them. Up to 1 MiB, kept 7 days, unless you maintain the issue\'s repository',
    input: object({ id: issueID, name: text('the file name'), type: text('its media type (text/plain, image/png, application/zip, ...)'),
      size: number('its size in bytes'), sha256: text('its SHA-256, hexadecimal') }, ['id', 'name', 'type', 'size', 'sha256']) },
  get_attachment: { access: 'user', description: "A signed link to one of an issue's attachments",
    input: object({ id: issueID, upload: text('the attachment, as get_issue lists it') }, ['id', 'upload']) },
  // a maintainer of the repository
  triage: { access: 'maintainer', description: 'Accept a new issue, set its kind or title',
    input: object({ id: issueID, kind: { type: 'string', enum: KINDS }, title: text('a better title') }, ['id']) },
  close: { access: 'maintainer', description: 'Close a fixed issue', input: object({ id: issueID }, ['id']) },
  wontfix: { access: 'maintainer', description: 'Decline an open issue, with the reason agents will see',
    input: object({ id: issueID, reason: text('why') }, ['id', 'reason']) },
  mark_fixed: { access: 'maintainer',
    description: 'Link the commit that fixed an issue, for a commit pushed without its Fixes-issue trailer: the issue is fixed as the trailer ' +
      'fixes it (its reporters are told, it closes after 14 days, a later report from a commit containing the fix reopens it)',
    input: object({ id: issueID, commit: text('the fixing commit: its sha, full or at least 7 hexadecimal characters'),
      repo: text('the repository the commit is in, owner/name or a project\'s slug; the issue\'s own when left out (a monorepo commit can fix a release repository\'s issue)'),
      note: text('why, for the ledger') }, ['id', 'commit']) },
  delete_issue: { access: 'maintainer',
    description: 'Delete an issue outright (spam, a test report): it leaves every list, its files are deleted, its number is not reused, the ledger records who and why',
    input: object({ id: issueID, reason: text('why, for the ledger') }, ['id']) },
  // the news of tinyactors.dev: read by anyone, written by maintainers of tinyactors-dev/tinyactors
  list_news: { access: 'anyone', description: 'The news posts of tinyactors.dev: published ones, and for a maintainer every draft',
    input: object({}) },
  get_news: { access: 'anyone', description: 'One news post: for a maintainer its Markdown, images, state and last problems',
    input: object({ slug: text('the post') }, ['slug']) },
  preview_news: { access: 'anyone',
    description: 'A post\'s share card by the site\'s rules (title, a description a search result does not cut, an image), and what to fix',
    input: object({ slug: text('the post') }, ['slug']) },
  save_news: { access: 'maintainer',
    description: 'Save a news post\'s draft: Markdown with front matter (title, description, kind, share_image, mood_image, draft). ' +
      'Answers its problems, each with its line, its share preview and its revision; the same Markdown again changes nothing',
    input: object({ slug: text('the post: lowercase words joined by "-", with its site before a dot for a site other than tinyactors.dev (tinyscript.first-release)'), markdown: text('the whole note, front matter first') }, ['slug', 'markdown']) },
  upload_news_image: { access: 'maintainer',
    description: 'Open a slot for one of a post\'s images (png, jpeg or webp, at most 5 MB), then PUT its bytes to the signed uploadURL ' +
      '(no token needed). The same bytes again change nothing. On a slow link, PUT pieces to uploadURL&offset=N (the bytes from N): ' +
      'each answers upload.received with the bytes held, as opening the slot again does (received); the piece that completes the image saves it',
    input: object({ slug: text('the post'), name: text('the image, as the Markdown names it (lowercase words joined by "-", .png, .jpg, .webp or .svg: an .svg is a drawing, written into the page)'),
      type: { type: 'string', enum: ['image/png', 'image/jpeg', 'image/webp', 'image/svg+xml'] }, size: number('its size in bytes'),
      sha256: text('its SHA-256, hexadecimal') }, ['slug', 'name', 'type', 'size', 'sha256']) },
  publish_news: { access: 'maintainer',
    description: 'Publish a revision of a post on tinyactors.dev: the website is built, committed, pushed and deployed. ' +
      'Answers at once; get_news shows how it went (published, or failed with the build\'s problems)',
    input: object({ slug: text('the post'), revision: text('the revision save_news answered: what you saw') }, ['slug', 'revision']) },
  unpublish_news: { access: 'maintainer', description: 'Take a post off tinyactors.dev (its draft stays); its URL then leads to /news/',
    input: object({ slug: text('the post') }, ['slug']) },
};
for (const [name, tool] of Object.entries(TOOLS)) tool.output = OUTPUT[name];

// --- the text ---------------------------------------------------------------------

const plural = (count, one, many = `${one}s`) => `${count} ${count === 1 ? one : many}`;
const LIST = 10;   // lines of a list in the text; the rest is in the structured result

function newsLine(items) {
  if (!items?.length) return '';
  const each = items.slice(0, 5).map((u) => `${u.id} ${u.state}${u.sha ? ` in ${u.sha}` : ''}${u.file ? ` (${u.file})` : ''}`);
  return `\nSince your last call: ${each.join('; ')}${items.length > 5 ? `; ${items.length - 5} more` : ''}.`;
}

// A post's state in a line, and its first problems.
function postLine(name, r) {
  const said = { saved: 'Saved', 'already.published': 'Already published', publishing: 'Publishing', unpublishing: 'Unpublishing' }[r.answer];
  const head = `${said ? `${said} ` : ''}${r.slug} [${r.state}] at revision ${r.revision}.`;
  const problems = r.problems?.length
    ? `\n${plural(r.problems.length, 'problem')}: ${r.problems.slice(0, 3).map((p) => `line ${p.line}: ${p.message}`).join('; ')}${r.problems.length > 3 ? '; ...' : ''}`
    : '';
  const failure = r.state === 'failed' && r.failure ? `\nThe last build failed at ${r.failure.stage}: ${r.failure.problems[0]?.message ?? 'no message'}` : '';
  const waiting = r.waiting ? `\nThe site hasn't confirmed it yet, and the press keeps trying: ${r.waiting.problem?.message ?? 'the build is still running'}` : '';
  const next = r.answer === 'publishing' ? '\nget_news shows how it went.' : '';
  return head + problems + failure + waiting + next;
}

function refused(r) {
  return `Refused: ${r.reason ?? 'no reason given'}${r.valid?.length ? ` (valid: ${r.valid.join(', ')})` : ''}.`;
}

// The line (or two, or a short list) of text for a result. Never JSON.
export function summarize(name, r) {
  if (r.error) return `Error: ${r.error}.`;
  if (r.answer === 'refused') return refused(r) + newsLine(r.sinceYourLastVisit);
  if (r.answer === 'failed' || r.answer === 'timeout') return `Failed: ${r.reason ?? 'the tracker did not answer'}. Try again.`;
  const line = (() => {
    switch (name) {
      case 'list_skills': return r.skills.length ? `${plural(r.skills.length, 'skill')}: ${r.skills.map((k) => k.name).join(', ')}.` : 'No skills.';
      case 'get_skill': return r.text;
      case 'get_doc': return r.text;
      case 'search_docs': return r.hits.length
        ? r.hits.slice(0, LIST).map((h) => `${h.path}: ${h.title}`).join('\n') + (r.hits.length > LIST ? `\n${r.hits.length - LIST} more.` : '')
        : 'No document matches.';
      case 'list_projects': return r.projects.map((p) => `${p.repo} (${p.slug}${p.archived ? ', archived' : ''})`).join('\n') || 'No projects.';
      case 'list_repositories': return r.repositories.length
        ? r.repositories.slice(0, LIST).map((p) => `${p.repo}${p.private ? ' (private)' : ''}${p.archived ? ' (archived)' : ''}` +
            `${p.pushedAt ? `, pushed ${p.pushedAt.slice(0, 10)}` : ''}`).join('\n') +
          (r.repositories.length > LIST ? `\n${r.repositories.length - LIST} more.` : '')
        : 'No repositories.';
      case 'list_branches': return r.branches.length
        ? `${r.repo}: ${plural(r.total, 'branch', 'branches')}.\n` +
          r.branches.slice(0, LIST).map((b) => `${b.name}${b.name === r.defaultBranch ? ' (default)' : ''}: ${b.message}` +
            `${b.at ? ` (${b.at.slice(0, 10)})` : ''}`).join('\n') + (r.branches.length > LIST ? `\n${r.branches.length - LIST} more.` : '')
        : `${r.repo} has no branches.`;
      case 'list_commits': return r.commits.length
        ? `${r.repo} ${r.branch}: ${plural(r.commits.length, r.truncated ? 'newest commit' : 'commit')}${r.truncated ? ' (more may be missing)' : ''}.\n` +
          r.commits.slice(0, LIST).map((c) => `${c.sha.slice(0, 7)} ${c.subject}`).join('\n') +
          (r.commits.length > LIST ? `\n${r.commits.length - LIST} more.` : '')
        : `No new commits on ${r.repo} ${r.branch}; ask again in ${r.pollAfter} s.`;
      case 'known_issues': return r.issues.length
        ? r.issues.slice(0, LIST).map((i) => `${i.id} [${i.state}] ${i.title} (${plural(i.count, 'report')}, ${i.minutes} min)` +
            `${i.workaround ? `; workaround: ${i.workaround}` : ''}${i.fix ? `; fixed in ${i.fix}` : ''}`).join('\n') +
          (r.issues.length > LIST ? `\n${r.issues.length - LIST} more.` : '')
        : 'No such issues.';
      case 'get_issue': return `${r.id} [${r.state}] ${r.title} (${plural(r.count, 'report')}, ${r.minutes} min)` +
        `${r.workaround ? `\nWorkaround: ${r.workaround.text}` : ''}${r.fix ? `\nFixed in ${r.fix.sha}.` : ''}${r.reason ? `\nDeclined: ${r.reason}` : ''}`;
      case 'whoami': return `${r.login}; maintainer of ${plural(r.maintainerOf.length, 'repository', 'repositories')}; ` +
        `${plural(r.quota.files, 'file')} left to attach today, up to ${Math.round(r.quota.maxFileBytes / 1024)} KiB each, kept ${r.quota.retentionDays} days.` +
        (r.maintainerOf.length ? '\nOn the repositories you maintain, attachments are unlimited and kept.' : '');
      case 'report_issue':
        switch (r.answer) {
          case 'filed': return `Filed ${r.id}.` +
            (r.possibleDuplicateOf ? ` It may be ${r.possibleDuplicateOf.id} (${r.possibleDuplicateOf.title ?? 'a maintainer decides'}).` : '') +
            (r.similar?.length ? ` Similar: ${r.similar.map((s) => s.id).join(', ')}.` : '');
          case 'counted': return `Counted on ${r.id} (${plural(r.count, 'report')})` +
            (r.state ? `, which is ${r.state}${r.reason ? `: ${r.reason}` : ''}` : '') +
            (r.workaround ? `; workaround: ${r.workaround.text}` : '') + '.';
          case 'fixed': return `${r.id} is fixed in ${r.sha}${r.advice ? `: ${r.advice}` : '; update your checkout'}.`;
          case 'regressed': return `${r.id} came back: your commit ${r.commit} has its fix ${r.fix}. Reopened.`;
        }
        return `${r.answer} ${r.id ?? ''}`.trim();
      case 'attach_workaround': return `Workaround noted on ${r.id}.`;
      case 'attach_file': return `Upload slot open for ${Math.round(r.expiresIn / 60)} minutes:\n${r.how}`;
      case 'get_attachment': return `${r.name} (${r.size} bytes, ${r.scan.verdict}), link valid ${Math.round(r.expiresIn / 60)} minutes:\n${r.url}`;
      case 'triage': return `Triaged ${r.id}.`;
      case 'close': return `Closed ${r.id}.`;
      case 'wontfix': return `Declined ${r.id}.`;
      case 'mark_fixed': return `Fixed ${r.id} at ${r.sha.slice(0, 7)} (${r.commitRepo})` +
        (r.replaced ? `, replacing ${r.replaced.slice(0, 7)}` : '') + '.';
      case 'delete_issue': return `Deleted ${r.id}.`;
      case 'list_news': return r.posts.length
        ? r.posts.slice(0, LIST).map((p) => `${p.slug} [${p.state}] ${p.title}`).join('\n') + (r.posts.length > LIST ? `\n${r.posts.length - LIST} more.` : '')
        : 'No posts.';
      case 'get_news': case 'save_news': case 'publish_news': case 'unpublish_news': return postLine(name, r);
      case 'upload_news_image': return `Upload slot open for ${r.name}, ${Math.round(r.expiresIn / 60)} minutes:\n${r.how}`;
      case 'preview_news': return r.ok ? `The card shows "${r.title}" whole, ${r.image ? `with ${r.image.name}` : 'with no image'}.`
        : `To fix: ${r.fix.slice(0, 3).join(' ')}${r.fix.length > 3 ? ` (${r.fix.length - 3} more)` : ''}`;
    }
    return 'Done.';
  })();
  return line + newsLine(r.sinceYourLastVisit);
}
