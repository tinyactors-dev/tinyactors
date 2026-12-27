# AGENTS.md: copywriter

The tinyactors copywriter: a reviewer that improves a website's copy in
place. Pick an element on a page (or select text), ask Gemini for better copy (typed or spoken),
preview the replacement in the page, keep or undo it, add notes, and export
the kept changes as a work packet a coding agent applies to the site's
sources. Its first user is the maintainer, improving www.tinyactors.dev.

It ships two ways from one code base:

1. **Chrome extension** (Manifest V3, side panel), downloaded as a ZIP from
   https://www.tinyactors.dev/copywriter/ and loaded unpacked.
2. **Embedded widget** on www.tinyactors.dev itself, for a phone: turned on
   per device at /copywriter/, then a launcher on every page opens the same
   panel in a Shadow DOM bottom sheet.

The repository root's `AGENTS.md` applies (commits on `main`, acronyms,
`mise run` tasks in Ruby), except that this is an **application with its own
life cycle**: it depends on the *released* `@tinyactors/wasm` from npm
(pinned in `package.json`), never on the working tree's packages. Commits
are scoped `copywriter` (`feat(copywriter): ...`).

The design packet it was built from is in `spec/` (the "visual reviewer"
specification v1.7: `packet-README.md`, `packet-AGENTS.md`,
`implementation.xml`, `second-pass.xml`, `io-processors.xml`,
`model-tools.xml`, `work-packet.xsd`, `widget-mock.html` and its
screenshots). It is a reference, not a contract: where this file and the
packet disagree, this file wins. Read and query XML with `sxml` (pinned in
`mise.toml`; `sxml xquery`, `sxml xpath`, `sxml validate`), not grep or
one-off Python.

## Decisions (made without the maintainer; change them here)

- **Scope.** One user, a handful of pages, no server. Text annotations,
  Gemini suggestions, in-page preview, keep/undo, notes, page-level chat,
  push-to-talk voice, export. No accounts, no sync, no Live API session
  (push-to-talk records a clip and sends it inline to `generateContent`;
  Hydrogen accepts audio input but is not a Live model).
- **Model.** Default `gemini-4-hydrogen` (Gemini 4 Hydrogen, released
  2026-11-12, successor of 3.8 Flash; function calling and audio input
  supported). The list comes from `GET /v1beta/models` with the user's key,
  filtered to models whose `supportedGenerationMethods` include
  `generateContent` and whose name starts with `gemini-`; until it loads,
  or when it fails, the hard-coded list in `src/core/models.mjs` is used.
- **Thinking.** Every generateContent request sets `generationConfig:
  {maxOutputTokens: 65536, thinkingConfig}` with the user's level
  (`settings.thinking`, default `high`): `{thinkingLevel, includeThoughts:
  true}` for Gemini 3 and 4, where `xhigh` goes only to the models that
  take it (Gemini 4 Hydrogen and Neon; Carbon, Argon and every 3.x answer
  400, checked against the API on 2026-11-23) and is `high` elsewhere, and
  a refused level is tried once more at `high`; `{thinkingBudget}` (1024,
  8192, 24576) for gemini-2.5, which this key can no longer call (404),
  so that mapping is Google's documented field, unverified here. Parts
  marked `thought` are never the answer: the last summary is the model
  message's `thoughts`, and `seconds` the time the request took. An answer
  cut at `MAX_TOKENS` keeps what it said; one cut before saying anything
  is an error that suggests a lower level.
- **Answer length** (`settings.length`: short, medium, long; default
  short) is an instruction for the model's own words in the page chat and
  an annotation's conversation (short: one or two sentences; medium: a
  short paragraph; long: a thorough answer with reasons), never for the
  rewrites, whose length follows the voice. It sets no token cap:
  thinking counts against `maxOutputTokens` (checked: a cap of 200 at
  high thinking spent 197 tokens thinking and was cut), so a cap would
  cut thinking and function calls first; it stays 65536.
- **Google's built-in tools** (`settings.tools`: `search`, Google Search
  grounding, off by default; `url`, URL context, the model reads pages a
  message names, on; `code`, code execution, off) go in every request
  beside our functions, with `toolConfig.includeServerSideToolInvocations:
  true`, without which Gemini 4 Hydrogen and 3.8 Flash refuse the
  combination (400; checked 2026-11-23, both models, each tool alone and
  all three). A transcription uses none. The web pages an answer was
  grounded on (`groundingMetadata.groundingChunks`) are its message's
  `sources`, also when they come with the follow-up after a reply of
  function calls only (which sends each call's `id` back); the export
  lists an annotation's sources.
- **Voice.** A clip is transcribed before it is a message: one
  generateContent request with the audio inline, an instruction to
  transcribe verbatim with no commentary, no tools and thinking `low`, on
  the user's model. The transcript is the user's message (`spoken: true`),
  sent to the conversation as text and used as the note in exports.
- **Key (BYOK).** The user's own Google AI Studio key. Extension:
  `chrome.storage.session` by default, `chrome.storage.local` when
  "Remember on this device" is ticked. Embedded: `sessionStorage`, or
  `localStorage` when remembered. The key never enters a chart's datamodel,
  a log, IndexedDB or an export: actors name it by nothing at all; the
  `model` processor reads it from the credentials adapter per request.
- **One actor host, in the panel's own context**, not a Worker (the packet
  said a Worker; one user does not need it). Extension: the side panel
  page. Embedded: the site's page. Charts run on `datamodel: 'quickjs'`, so
  the extension's CSP needs only `'wasm-unsafe-eval'`.
- **Storage.** IndexedDB (`copywriter` database) in the panel's origin:
  annotations per page URL, the page chat's conversations per page URL,
  settings (not the key: the model, thinking, the voice when edited, the
  last set of audiences used), audiences (one list for every page), each
  page's own set of audiences (`pages`, by URL; the database's version 4
  added it: the settings' `audienceIDs` stay as the last set used, the set
  of every page without its own, and no page gets one by the upgrade),
  and each page's revision plan (`plans`, by page URL; version 5), the
  last reading of each site (`sites`, by origin) and each page's last
  criteria check (`checks`, by page URL; version 6). Kept changes
  are re-applied to a page when it is opened again.
- **Export.** A ZIP with `packet.xml` (valid against `spec/work-packet.xsd`,
  copied into the ZIP), `CHANGES.md` (a prompt a coding agent can follow:
  per page, its kind and audiences, the original text, the replacement,
  the note, the anchor, the need a finding or gap is about, and the
  page's acceptance criteria; then the tasks a plan gave other pages
  ("Other pages"), the pages it proposed ("Proposed pages") and the site
  audiences the reviewer edited, as tasks to update them) and
  `README.md` (which tells the coding agent to check each criterion and
  to update the `answers` of the page's sources in `website/content/` for
  the needs its changes answer, pointing at website/README.md). On a phone, "Copy for agent" puts `CHANGES.md` on the
  clipboard, since a download there is awkward.
- **Pick mode.** The main way to choose what to review (the maintainer,
  2026-11-23: selecting text on a phone raises the system's text menu over
  the widget). One tap on the pick button enters it; then a tap or click
  on the page picks the nearest text block (p, li, h1-h6, blockquote,
  figcaption, td, th, dt, dd, a button's, link's or label's text, or any
  element with text of its own) that fits one annotation, outlined in
  pine by an overlay over it, never by the page's own styles, and that is
  the selection (the element's whole text, its CSS path, the text around
  it). The same element again picks its parent block, while that fits.
  While picking, the page's text cannot be selected (no system menu) and
  a tap there opens no link and presses no button; a mouse shows a dashed
  outline of what it would pick; the phone's sheet lowers to its least
  height. It ends with an annotation of the pick (the sheet rises again
  and shows it), the pick button again, or Escape. Selecting text still
  works outside pick mode.
- **Voice and audiences** (the maintainer, 2026-11-23: a persona is who
  reads, not how we write). The **voice** is how to write: the website's
  voice (`website/content/site.xml`, the voice `literal`) by default,
  editable in Settings, never deleted; saved empty it is the default
  again. The **audiences** are who reads: each a name, who they are, what
  they know, what they want from the page, the tasks they came to do and
  their objections. None by default; one or several are active. They are
  added and edited in Settings or by the model (`define_audience`,
  `use_audiences`, from the page chat or an annotation's conversation;
  asked "who is this page for?" it proposes them), and deleted in
  Settings. The system instruction gives the voice, then the active
  audiences, and asks each rewrite's rationale to name the audience need
  it serves; an annotation keeps the names of the audiences its rewrites
  were written for (`audiences`), which the export prints ("Written
  for"). The database's version 2 moved an edited default persona's
  instructions to the voice and dropped the other personas.
- **A page's voice is the site's** (the maintainer, 2026-11-26: voices
  "fetched from metadata, just like audiences"; website/README.md,
  "Audiences and page kinds: the convention"). A page's head links the
  voice it is written in (`<link rel="voice">`, one file of the
  `https://www.tinyactors.dev/ns/voice` namespace holding every rule).
  Opening a page reads it once a session (`parseVoice` and
  `voiceInstructions` in `src/core/site.mjs`), and every request about
  that page (a rewrite, the page chat, a reading, the plan) is told that
  voice. The Settings voice (the default, or the reviewer's edit) is for
  pages that link none or whose file cannot be read; Settings names the
  page's voice above it. A voice is not stored: the site owns it, and a
  change to a rule is a change to `website/content/site.xml`.
- **Pages remember their audiences** (the maintainer, 2026-11-23). The
  active audiences are the open page's set: choosing them (Settings'
  switches, a strip chip's menu, the model's `use_audiences` or
  `define_audience {use: true}`) writes the page's set, and opening a page
  activates its set; a page without one writes for the last set used on
  any page. A page with no set, first opened with a key and saved
  audiences (or when a key is first saved on it), is asked about once:
  one request at `low` thinking with no thoughts, the page's first 6,000
  characters and the audiences' names and descriptions, the function
  `page_audiences {names}` forced (`functionCallingConfig` `ANY`;
  `SUGGEST_RULES`). Its answer is a suggestion (`page.audienceSuggestion`),
  never applied by itself: accepted, adjusted (choosing a set) or
  dismissed (the set in use becomes the page's). The `model` processor
  answers it by name when it comes (`model.audiences` to the page's
  actor), so opening a page never waits for it. Checked on 2026-11-23
  (Gemini 4 Hydrogen, the three starting audiences): the home page got
  all three, /about/ none, /guides/testing/ the workflow developer, each
  in 1 to 2 s. The export says which
  audiences each page is for ("For:" under its heading in `CHANGES.md`).
- **Pages say what they are for** (the maintainer, 2026-11-23: "that
  information should be used to populate the copywriter's audience store
  initially"; website/README.md, "Audiences and page kinds: the
  convention"). A page's head names its kind (`<meta name="page-kind">`:
  `pitch`, the maintainer's fifth kind for a reader deciding whether to
  adopt, then Diátaxis's `tutorial`, `how-to`, `reference`,
  `explanation`) and its audiences (`<link rel="audience">`, one file each,
  in order: the first is the main audience). Which needs a page or a
  section answers is not in the HTML (the maintainer, 2026-11-23): the
  site's sources say it (`answers` in `website/content/`), which only the
  repository's tools read. The page adapter reads the head (`page.purpose()`);
  the core fetches each linked file (`fetchFile`: the widget's same-origin
  fetch, the side panel's, whose host permissions cover http(s)) and
  parses it (`src/core/site.mjs`: DOMParser in a browser, a small
  namespace-aware parser in Node.js, both tested against the published
  files in `test/fixtures/audiences/`). A file not in the store is added
  as a **site audience** (`source: 'site'`, its `url`, `siteID`, its needs
  as `items` with their ids, one line each in the editable fields, a hash
  of its text, and its copy `site`); one whose hash changed is updated,
  unless the reviewer edited it: the edit stays and it is `diverged`, and
  the export asks to update the audience in `website/content/site.xml`
  with the fields that differ. A file that cannot be fetched keeps the
  stored copy. There are no starting audiences any more: a stored one of
  source `starter` whose name a site audience has is replaced by it (and
  the sets that named it name the site's), the others stay. A page that
  links audiences takes them as its set, in order, unless the reviewer
  chose one for it; it is never asked for a suggestion, which only pages
  without links get. Deleting a site audience lasts until a page links it
  again. The structure is used: a reading's checklist is the file's needs
  with their ids (`needID`, `audience.need`), each judged from the page's
  text alone; a `doubt` finding names its item (`needID`); each item gets
  the kind of page where it belongs (`report_coverage`'s `kind`). Rewrites and the page chat are told the
  page's kind and what it requires (`KIND_RULES` in `src/core/site.mjs`),
  its main audience, and that the kind wins (`KIND_WINS`: a need that
  belongs on another kind of page gets a link, not a paragraph, and the
  rationale says so). The export prints each page's kind beside its
  audiences ("Kind: pitch. For: …"), each finding's and gap's need, and
  each gap's kind. Checked against the API on 2026-11-23 (`mise run
  read-eval`, which reads a page as the audiences it links and sorts the
  claims of its sources (the `answers` of its purpose and sections in
  `website/content/pages` and `content/guides`, read with sxml) into
  confirmed and doubted by the readings' statuses; Gemini 4 Hydrogen,
  readings at medium): the home page (pitch, three audiences, 34 needs)
  in 42 s side by side, 27 to 42 s a reading, 6 to 8 findings each, every
  need given a kind; of its 11 claims 6 were confirmed and 5 doubted, each
  doubted claim with a `doubt` finding naming its need
  (agent-platform.memory, .idle-sessions, .agent-charts;
  tech-lead.failure-semantics, .test-suite); /guides/testing/ (how-to, two
  audiences) in 33 s, 2 claims confirmed and workflow-tester.test-timeouts
  doubted (no CI command).
- **Rewrites side by side** (the maintainer, 2026-11-23). With two or
  more audiences active, an annotation's rewrites (a message, Suggest, a
  note that asks at once) are one per active audience, each a
  `propose_rewrite` with `audience` set to its name, and maybe one with
  `everyone`; each suggestion keeps its `audienceID` (null: for everyone),
  in the audiences' order, the one for everyone last; a kept one is
  exported as written for its audience. A finding, one audience's, and a
  page with one or no audience active get one rewrite at a time, with no
  `audienceID`.
- **Reading as an audience** (the maintainer, 2026-11-23). "Read as"
  an audience (from its chip in the list, its row in Settings, "Read as
  all active", or the page chat's `read_as` tool when the reviewer asks
  how a reader would see the page) has the model read the whole page
  (`page.context()`) as that reader, with the voice and the audience's
  description, knowledge, wants, tasks and objections, and report with
  function calls only (`report_finding`, `report_coverage`; one call per
  finding and per item, in one answer). Checked against the API on
  2026-11-23 (`mise run read-eval`: the live home page in Chromium, the
  three starting audiences side by side, Gemini 4 Hydrogen at high
  thinking): 40 to 85 s a reading, 7 or 8 findings each, every anchored
  one on the page (5 to 7 placed), a coverage call for every item. The
  `replacement` parameter is required and empty when nothing on the page
  helps: optional, Gemini left it out of every finding. A reading thinks
  at `medium` unless the reviewer picked `low` (`readingThinking`; their
  level stays for rewrites and chat): the same eval on 2026-11-23 took 67
  to 119 s a reading at high and 33 to 42 s at medium, both 8 findings
  each (6 or 7 placed), 0 problems, 4 and 5 rewrites, and as many checklist
  items answered or more (3, 3, 4 at medium against 3, 0, 4). A **finding** is where
  the reader gets stuck: `objection` (raised or left unanswered),
  `task` (no next step), `doubt` (a claim without proof or source),
  `jargon` (a word they would not know), `missing` (something they want
  that the page lacks); at most eight, each with the page text it attaches
  to (resolved with `page.anchor`; not found, or `missing`: page-level),
  a one-sentence explanation in the reader's terms, a short `need` and
  maybe a rewrite (its first suggestion). Each becomes an ordinary
  annotation (source `audience`), so keep, dismiss, preview and export
  work unchanged; a page-level one is never previewed and is exported as
  an item to add. The **checklist** is a site audience's needs, one item
  each with its id, or another audience's wants, tasks and objections
  split into items (`checklist` in `src/core/audiences.mjs`: one per
  quoted question, per semicolon part and sentence; tasks also at commas), each `answered` (with the anchor of the text that answers it),
  `partial` or `missing`; a gap can be made an open item (page-level,
  kind `missing`), and the export lists the rest under "Gaps by audience".
  Reading an audience again replaces its untouched findings (draft or
  suggested, no note, no message, no text of the reviewer's) and keeps
  the rest; a finding the reviewer acted on is not reported again. One
  reading per audience and page is kept (the database's version 3 added
  the `readings` store).
- **Conversations.** The page chat has any number of conversations per
  page; a new one starts empty and the model reads only the open one.
  Each is an actor of `charts/conversation.scxml` while it is open (the
  core ends it and starts another on `chat.new`, `chat.open` and `talk`),
  and a record in the store (`{page, id, audienceID?, messages,
  updatedAt}`). A page opens on its newest. The database's version 2 made
  a page's one chat its conversation `c0`.
- **Talking to an audience** (the maintainer, 2026-11-23). A conversation
  is held with the editor (`audienceID` null) or with one audience, set
  when it starts: the `talk` command (an audience chip's menu, the
  checklist), or the editor's `talk_to {audience}` tool when the reviewer
  asks for it ("let me talk to the tech lead"), which opens the new
  conversation at once (its message keeps a chip that opens it again).
  The model then speaks in the first person as that reader, from the
  audience's description, knowledge, wants, tasks and objections, its last
  reading of this page (the checklist with its statuses and where it got
  stuck), and the page's text (`TALK_RULES`, `TALK_LENGTHS` in
  `src/core/reviewer.mjs`): it never invents facts about the product, and
  says what the page does not answer as the reader would ("The page
  doesn't tell me whether…"). Its tools are `TALK_FUNCTIONS` only, no
  rewrites and no built-in tools (it answers from the page): `update_audience
  {name, description?, knows?, wants?, tasks?, objections?}` when the
  reviewer corrects who it is (the `model` processor keeps only the fields
  that change, as `changes` `[{field, before, after}]`; `settings` saves
  them, so later readings and conversations use them), and `note_gap
  {item, explanation}`, which becomes a page-level open item of kind
  `missing`, the audience's finding, as a reading's gap does. Back to the
  editor is any other conversation: `chat.new` starts one with the editor.
  Use: checking and sharpening the audience itself. Checked against the
  API on 2026-11-23 (`mise run talk-eval`: the live home page, the three
  starting audiences, "What would make you close this tab?" then a
  correction; Gemini 4 Hydrogen at high thinking): 8 to 21 s an answer,
  each in the first person, quoting the page and saying what it does not
  tell, no number the page lacks; every correction an `update_audience`
  of the fields it touched. Asked to note every gap, the first answer
  noted three or four; `TALK_RULES` now asks for the one that matters
  most, at most one per answer, none already noted or found.
- **Revising a page** (the maintainer, 2026-11-23: conflicting needs of
  different audiences are resolved by placement). "Revise page" makes one
  plan for the whole page from everything the reviewer gathered: the
  page's kind and audiences (main first), every need with what the last
  readings found of it (status, the kind of page it belongs on), the open
  findings, the kept changes and open notes, the voice, the items the
  reviewer already decided, and the **site map**: the site's other pages
  with their kind and audiences, from `${origin}/llms.txt` and the first
  line of each page's Markdown ("Kind: … For: [name](file), …",
  website/render/markdown.xsl), read once per origin and session
  (`siteMap` in `src/core/site.mjs`; none for a site without llms.txt,
  and a page whose Markdown fails keeps its title). One request at the
  reviewer's thinking level, with `PLAN_FUNCTIONS` only (`src/core/plan.mjs`):
  `plan_item {action: rewrite | add | cut | link | move, needs, target:
  'here' | a URL or path | 'new', original_text?, text, target_text?,
  where?, reason, criteria, conflict?}` and `new_page {title, kind,
  audiences, outline, needs?, reason?}` (`PLAN_RULES`). The page's kind
  and main audience win on it: a need that belongs on another kind of page
  gets one short line and a link here plus a task for the page of its
  kind and audience, an existing one or a new one; never a paragraph here.
  `planOf` enforces it whatever the model did: a rewrite or an add here of
  a need whose kind (from the readings) is not the page's keeps the needs
  that fit, and each other need becomes a `link` (`routed`) to the best
  page of its kind (its audience's main page first; `bestPage`) or to a
  new page, its `conflict` saying where ("tech-lead.failure-semantics
  belongs on an explanation page: linked to /about/."). Every item carries
  a criterion per need, checkable by reading the site, each naming its
  page (a link has one here and one for its target); unknown need ids and
  actions are dropped, a cut of text not on the page too. The reviewer
  accepts or rejects each item (or accepts all): an accepted rewrite or
  cut is an annotation here (source `plan`, the plan's text its
  suggestion, '' for a cut, previewed and kept as usual), an add a
  page-level open item with the drafted copy, a link an annotation of the
  sentence it replaces (or a page-level item) plus a task for its target,
  a move or a new page a task only. Planning again replaces the undecided
  items and keeps the decided ones, as readings do. The export lists each
  page's "Acceptance criteria" (of its accepted items, and of kept
  changes that name a need), "Other pages" (each target with its needs,
  what to write there and its criteria) and "Proposed pages" (kind,
  audiences, outline, criteria); `packet.xml` maps the tasks and new pages
  to design tasks and the criteria to `acceptance`. An item that places a
  need elsewhere carries its `conflict` (the model's, else its reason). A
  link's criteria are split by page: one about the link, or whose subject
  is this page, is here's; any other the target's (a new page takes the
  plan's criteria for it). Checked against the API on 2026-11-23 (`mise
  run plan-eval`: the live home page read as its three audiences in 33 s
  at medium, then planned with 22 pages of the site map; Gemini 4
  Hydrogen at high thinking): 115 s, 12 items (3 rewrites and an add here,
  8 links: to /chat/, /about/, /performance/, /guides/testing/,
  /changelog/ and 3 to new pages) and 3 new pages (two explanations, "When
  to use tinyactors" and "Failure semantics and crash recovery", and a
  reference, "Maintainers and support"), every original on the page, no
  number the page or the site map does not state; the core routed one
  need (agent-platform.why-scxml, an explanation's, linked to /about/).
  The model gave no `conflict` and wrote some criteria about this page in
  a link's list, which is why both rules above exist. The same day in
  the widget (Pixel 7, the deployed site): read as the three audiences in
  37 s, planned in 118 s (12 items, 3 new pages), a rewrite and a link
  accepted, the rewrite previewed in the hero. The site map leaves the
  page out by its path, so a URL with a query does not list itself. A
  plan thinks at `medium` unless the reviewer picked `low` or `xhigh`
  (`planThinking`; high is the default, not a choice): `mise run
  plan-eval` on 2026-11-23, the live home page, high then medium: 85 s
  against 40 s, 12 items against 11 (3 and 2 rewrites, 1 add each, 8
  links), 5 new pages against 3 (medium merged "when to use" with "how it
  compares" and crash recovery with the single process), no original off
  the page either way, and the same names the site does not state in
  both (Rivet, Cloudflare Durable Objects, XState in a comparison item).
  The evals' invented-fact check (`tools/facts.mjs`) reports numbers,
  capitalized names not at a sentence's start, CamelCase, acronyms,
  `@scope/packages`, `node:modules`, calls and code in backticks, and
  URLs that no page of the site states (every page's Markdown in
  llms.txt), as a line per item, never a failure.
- **The site view** (the maintainer, 2026-11-23: the last step of the
  audience work). Every need of the site's audiences against the pages
  (`siteGrid` in `src/core/grid.mjs`, from the store's readings and plans
  of every page of this origin and the site map): per audience, its needs
  (the file's order) and the pages the site map gives it (the pages it is
  the main audience of first, then those that name it, then any other read
  as it), each cell the status of that page's latest reading as that
  audience, or unknown when it was never read; a need also shows the
  accepted plan items that route it to a page (`routes`) and the new pages
  not rejected that answer it. "Read the site" (`site.read {urls?}`; every
  page of the site map with audiences when none are named) reads each page
  as its own audiences in the background: a coordinator actor
  (`charts/site.scxml`) given the jobs, at most `SITE_CONCURRENCY` (3)
  readings at once, each its own reading actor, a failed one counted and
  named while the others go on, cancellable (`site.cancel`: a reading
  under way ends as cancelled and the one it replaced is back). A page
  that is not the open one is fetched as served (`fetchPage`, the
  platform's: the HTML parsed with DOMParser and read as `context()` reads
  the live page, `readHTML` in `src/platform/dom.mjs`, with its head's
  kind and audiences), read without findings (they could not be placed on
  a page the panel does not show; the last reading's stay), and its
  answers come by name, so neither a command nor opening a page waits for
  a reading of the site. A page's audiences not in the store yet are added
  from the site map's links to their files, as a page's own links are.
  `site.open {url}` opens a page (`page.open`: the widget navigates, the
  side panel activates the page's tab or opens one).
- **Verification** (the maintainer, 2026-11-23). A reading keeps its
  history: the summaries of the readings it replaced (`history`, newest
  first, at most `MAX_HISTORY` (5): when, the hash of the text, each
  item's status). A reading records the hash of the page's text as served
  (`textHash`; the open page's is read when it is opened, from its HTML
  as served, so the reviewer's previews never count), and a page whose
  hash now differs from its last readings' is `changed`: the panel offers
  "Check changes" (`verify`), which reads the page again as the same
  audiences and checks the acceptance criteria the accepted plans set for
  it (`criteriaFor`: every page's accepted items whose criterion names
  this page; an item whose annotation was dismissed or deleted does not
  count), as a site reading of one page. The comparison (`compare`):
  each need whose status rose (missing → partial → answered) improved,
  each that fell regressed, the rest unchanged, and before → after
  answered counts per audience. A criteria check is one cheap request
  (thinking low, no thoughts, `report_criterion {number, met, quote}`
  forced; `CHECK_FUNCTIONS`, `CHECK_RULES`, `checksOf` in `src/core/plan.mjs`)
  over the page's text and its links (`text → path`), a quote not on the
  page dropped; criteria for other pages are checked when those pages are
  read (each site reading checks every page it reads). The export ticks
  the criteria the last check found met ("- [x] … Met already: “quote”.",
  "Met already:" in `packet.xml`'s acceptance).
  Checked against the API on 2026-11-23 (`mise run site-eval`: the live
  site, six pages (/, /chat/, /guides/testing/, /performance/, /about/,
  /guides/snapshots/) read as their own audiences, 13 readings at most
  three at once, Gemini 4 Hydrogen, readings at medium): 162 s, none
  failed, 25 to 43 s a reading; answered on some page read: agent-platform
  5/11, tech-lead 5/13, workflow-tester 6/10. Against the content's
  `answers=` (website/build/needs.json): 8 claims the readings found only
  partial (agent-platform.memory on / without the benchmark,
  .idle-sessions on / and /chat/ without the store's setup,
  .agent-charts on /, tech-lead.failure-semantics on / and
  /guides/snapshots/ without what a crash loses, .test-suite on / with no
  link to the suite, workflow-tester.test-timeouts on /guides/testing/
  with no CI command), and 16 needs found answered where the content
  claims nothing (tech-lead.license on every page from the footer,
  .release-history from the top bar, the chat tutorial's code-first,
  evaluate, simulated-clock, written-flow, no-mocks and one-workflow).
  `tools/verify-eval.mjs` (the live home page read and planned at medium,
  a rewrite and a link accepted and kept, the page as served then the
  changed one): the change was seen, Check changes took 36 s, 2/11 → 2/11,
  4/13 → 4/13 (tech-lead.release-history fell to partial,
  .lock-in rose), 4/10 → 5/10; of the three criteria for the page two
  were met with quotes and the link's (a claim about /performance/ too)
  not.

## Layout

```
copywriter/
  charts/*.scxml          the actors (quickjs datamodel), one file each
  src/core/               platform-free: the host, the processors, Gemini, IndexedDB, export
    reviewer.mjs          createReviewer(adapters) → Reviewer (the facade below)
    models.mjs            the hard-coded model list and the models.list call
    gemini.mjs            generateContent with tools and thinking, transcription
    store.mjs             IndexedDB (and an in-memory store for tests)
    packet.mjs            the work packet: XML, Markdown, ZIP (no dependency)
    site.mjs              what a page says it is for: audience files (parse, items, edits, divergence), page kinds, the site map
    plan.mjs              the revision plan: its functions and rules, planOf (read and route the items), bestPage;
                          the criteria check's function, rules and checksOf
    grid.mjs              the site view (siteGrid), a reading's history and comparison (summaryOf, historyOf,
                          compare), the criteria accepted plans set for a page (criteriaFor), textHash
    charts.mjs            the charts' text, imported by the bundle
  src/ui/                 the panel: plain DOM + Lucide icons, renders ViewState, dispatches commands
    panel.mjs             mountPanel(root, reviewer, {layout: 'sidebar'|'sheet', onTall?}); its scrolling area is a div, so
                          the host page keeps its one <main>; onTall(on) when the checklist, a conversation with a
                          reader, or rewrites side by side waiting to be compared (until one is previewed)
                          open (true) or close (false): the widget's sheet rises to its high size (75%) when
                          lower and goes back to where it was, unless the reader dragged it meanwhile
    panel-css.mjs         its stylesheet as a string (a ShadowRoot adopts it; no bundler loader)
                          The thread: a transcript is the user's bubble with a small mic (a bubble
                          of dots while it is transcribed); a reply that thought has a collapsed
                          "Thought for N s"; an audience call is a chip that opens the audience in
                          Settings. Settings: the model, a segmented Thinking control, the voice,
                          the audiences (each a switch, an editor and delete), Answers (short, medium,
                          long) with a switch per built-in tool. A grounded answer's sources are small
                          numbered links under it.
                          Reading as an audience: the list opens with a strip of small chips, one per
                          active or read audience (its initials; once read, answered/items; spinning
                          while it reads), each a menu (Read as or Read again, Checklist, Edit
                          audience), and "Read as all active" when more than one is active; Settings'
                          audience rows and the chat's `read` chips read too. The checklist view: one
                          line per item with a glyph (answered ✓, partial half circle, missing empty
                          circle); a tap unfolds why and shows an answer on the page; a gap's quiet +
                          makes it an open item, then links to it; the reading's findings follow. A
                          finding's row shows its kind as the icon with the audience's initials on it
                          (no words; the tooltip names them); a page-level one is set in italics and
                          never previewed; its detail says the finding in the reader's words.
                          Talking to an audience: "Talk to this reader" in a strip chip's menu and a
                          button in the checklist's head. The header shows the reader (initials and
                          name; the tooltip says who they are), the reader's messages carry their
                          avatar in an outlined bubble (no assistant style); an empty conversation
                          offers two first questions; an update is an "Audience updated" chip that
                          unfolds a diff (field, old struck, new); the editor's talk_to is a chip with
                          the reader's avatar that opens the conversation; listed conversations with a
                          reader carry its avatar. The new-conversation button goes back to the editor.
                          An update's diff is word by word (`wordDiff`: only the words removed struck, the
                          words added marked); checklist items show a capital first letter unless they start
                          with code (`displayItem`: "npm install" stays); a reading under way counts its
                          seconds in the checklist's head.
                          A page's audience suggestion is a quiet dashed pill that leads the strip: every saved
                          audience as its avatar, the suggested ones ticked first; a tap ticks or unticks
                          (adjust), the check takes the ticked ones, the cross keeps the set in use. A strip
                          chip's menu puts its audience on or off this page. Rewrites side by side: each card
                          for one audience carries its avatar (no words; the tooltip names it), the one for
                          everyone none; a row that swipes a card at a time (scroll snap, the next peeking)
                          in the sheet, a stack in the sidebar.
                          Site audiences: an avatar (strip chip, Settings row) of an audience from the page's
                          files carries a tiny globe at its foot (the tooltip is the file's URL), and a dot at
                          its shoulder once edited here (diverged). Settings opens with the page's kind, one
                          quiet word with its icon; the header's tooltip says it before the address. Checklist
                          items keep the file's order within each field, each ending in its kind of page as a
                          small icon (pitch megaphone, tutorial cap, how-to route, reference book, explanation
                          bulb; no words, the tooltip names the need and the kind).
                          Revise page: a wand in the header, at the list once the page has a reading or a
                          finding, opens the plan view (and plans at once the first time); its head counts the
                          decided items, how long ago, the site map's pages (a globe and a number), then a quiet
                          accept-all and plan-again. One line per item: the action as a glyph (rewrite pen,
                          add plus, cut scissors, link, move arrow, new page file-plus), the text on the page or
                          the copy (two lines, serif), the other page's short path, each need as a tiny avatar of
                          its audience (its id in the tooltip); accept (check) and reject (x) at the line's end,
                          shown on hover, focus or an open line (always, faintly, on touch); a need placed
                          elsewhere carries a split glyph whose tap shows the reason. A tap unfolds the copy,
                          what the target gets, why, and the criteria. Accepted: an arrow opens its annotation;
                          rejected: faded and struck. New pages follow under a file-plus count. An item's needs of
                          one audience are one avatar with a count ("TL×2"), the ids in its tooltip; a plan counts its
                          seconds while it plans.
                          The site view: a grid icon in the header, on a site with a site map, opens it (rising the
                          sheet). Its head says how many pages were read (while reading: a spinner, done/total and the
                          seconds; a failure a warning glyph with a count, the pages in its tooltip), then "Read the
                          site", or "Read N" once columns are ticked, and a stop while it reads. Per audience its avatar
                          and name, then a small grid: answered/needs in the corner, its pages as columns (those read first;
                          labels set
                          vertically, the home page a house, this page bold, a page never read dimmed; a tap ticks it to
                          read; one being read pulses), one row per need (its id without the audience, its words in
                          the tooltip; the column stays as the grid scrolls sideways); a cell is the checklist glyph
                          (answered, partly, not) or a dim dot (never read), with a tiny arrow where an accepted plan
                          sends the need; the last column an arrow or a file-plus for routes to pages not in the grid
                          and proposed pages. A tap on a cell unfolds the page's title, the need and why, with an
                          open-page arrow.
                          Check changes: on a page that changed since it was read, a quiet dashed "Check changes" ends
                          the strip; it reads again and opens the changes view (once compared, a compare icon there
                          opens it): per audience its avatar and before → after answered counts (the after count pine
                          when it rose, madder when it fell), the needs that fell first (a down arrow, madder), then
                          those that rose (a check, pine) and a count of the unchanged; then the criteria with a
                          checklist icon and met/total, each met (check), not met (x) or not checked (circle), a tap
                          showing its quote.
  src/platform/dom.mjs    the page adapter's DOM side, shared: anchors, locate, preview/revert of Text nodes, highlights
  src/platform/extension/ manifest.json, service-worker.mjs, content.mjs (page adapter), sidepanel.html/.mjs, mic.html/.mjs
  src/platform/embed/     embed.mjs (launcher, Shadow DOM, page adapter on the live DOM), loader snippet
  site/                   the /copywriter/ page: download the extension, turn the widget on for this device
  test/                   node:test for charts and core (readings.test.mjs: the reading actors; audiences.test.mjs: pages' sets and side-by-side rewrites; site.test.mjs: what pages say they are for, site audiences; talks.test.mjs:
                          conversations with an audience; plans.test.mjs: revising a page, the site map of
                          test/fixtures/site/; verify.test.mjs: the site view's grid, the site reading's
                          coordinator (three at once, cancel, a failed page), history, Check changes, the criteria
                          check and the export's ticked criteria, against a fake Gemini that answers by what each
                          request asks); Playwright for
                          the panel over src/ui/mock-reviewer.mjs (?read=0: no reading yet; ?suggest=1: the page's
                          audiences suggested; ?diverged=1: the site audience edited here; ?site=0: no site map;
                          ?changed=1: the page changed since it was read; its site view, its plan, and its export
                          built by the real packet code, `reviewer.exported()`), the extension and the widget
                          (test/fixtures/page.html links the audience files of test/fixtures/audiences/)
  mise/tasks/             build, test, charts, eval, read-eval, talk-eval, plan-eval, site-eval (Ruby)
  tools/                  serve.mjs (the panel's preview), eval.mjs, read-eval.mjs, talk-eval.mjs, plan-eval.mjs and
                          site-eval.mjs, verify-eval.mjs (the real Gemini); facts.mjs (the evals' check for invented facts: numbers, names,
                          packages and URLs no page of the site states, from every page's Markdown in llms.txt)
  dist/                   build output (not in git): extension/, copywriter-extension.zip, site/
```

## The facade: `Reviewer`

`createReviewer({page, credentials, download, clipboard, store?, wasmURL?, fetch?, fetchFile?, fetchPage?, recorder?})`
(`src/core/reviewer.mjs`; `store` defaults to IndexedDB, `wasmURL` to the
package's own `tinyactors.wasm`, `fetchFile(url) → text` (an audience
file, llms.txt, a page's Markdown) to the platform's `fetch`;
`fetchPage(url) → {url, title, lang, headings, text, links, kind,
audiences}` (a page as served: the platforms fetch it and read it with
`readHTML`; without it no other page is read and the open page's hash is
of its live text); `fetch` (Gemini's) and `recorder` are for tests)
returns:

```js
reviewer.getState()            // ViewState, immutable snapshot
reviewer.subscribe(fn)         // fn(state) on every change; returns unsubscribe
reviewer.dispatch(command)     // a command object below; settles when its work is done (the actors idle, the model answered),
                               // rejects with an Error whose message is for the user (no selection, export with nothing kept, ...)
reviewer.ready()               // a promise: settles once booted, rejects when booting failed
reviewer.close()
```

Commands do not wait for each other (a note goes through while the model
works), only for the boot and a page being opened; `annotate` resolves to the new
annotation's id.

### ViewState

```js
{
  status: 'booting' | 'ready' | 'error', error?: string,   // error also when the store failed to save
  page: {
    url, title,
    kind,                                  // 'pitch' | 'tutorial' | 'how-to' | 'reference' | 'explanation' | null: what it declares
    mainAudienceID,                        // the first audience it links (a site audience's id), or null
    audienceSuggestion,                    // a page with no set of its own: { state: 'asking', audienceIDs: [] } while the
                                           //   model is asked which audiences read it, { state: 'ready', audienceIDs } until
                                           //   accepted, adjusted or dismissed; else null
    changed,                               // true: its text as served differs from what its last readings read
  },
  selection: { text, fits } | null,        // the page's current selection or pick, if any; fits false: more than one
                                           // sentence, heading or paragraph (another block, or over 600 characters)
  picking,                                 // true in pick mode (pick.start until pick.stop, an annotation, or Escape)
  settings: {
    hasKey, rememberKey, model, models: [{ id, label }],
    thinking,                              // 'low' | 'medium' | 'high' | 'xhigh'
    length,                                // 'short' | 'medium' | 'long': the model's own answers
    tools: { search, url, code },          // Google's built-in tools, each on or off
    voice: { instructions, custom, page }, // how to write; custom false: the default voice; page {name, url} | null: the voice the open page links, which its requests use
    audiences: [{ id, name, description, knows?, wants?, tasks?, objections?,
      source?, url?, siteID?, items?, diverged? }],  // who reads; source 'model': defined by the model (define_audience);
                                           //   'site': from the file at url (siteID its id there, items its needs
                                           //   [{id, field, text}], one line each in the fields; diverged: the
                                           //   reviewer's copy differs from the file)
    audienceIDs,                           // the active audiences, in order: the open page's own set, or, for a
                                           //   page that has none, the last set used on any page
  },
  annotations: [{                          // this page's, newest first
    id, state,                             // 'draft' | 'transcribing' | 'asking' | 'suggested' | 'previewing' | 'kept' | 'dismissed' | 'failed'
    original, anchorFound,                 // anchorFound false: the text is no longer on the page
    source,                                // 'typed' | 'model' (made by the page chat) | 'audience' (a reading's finding) | 'plan'
    plan?: { itemID, action, needs, criteria, target, where },  // source 'plan': the accepted item it was made of
    finding?: { audienceID, kind, explanation, need?, section?, item?, needID? },  // source 'audience': kind 'objection' |
                                           //   'task' | 'doubt' | 'jargon' | 'missing'; section: the heading a page-level
                                           //   one belongs under; item: {field, status, needID?, kind?} of the checklist gap it
                                           //   was made of; needID: the site need it is about (audience.need)
    pageLevel?,                            // true: no anchor (what the page lacks); never previewed, exported as "add"
    note,                                  // the user's note (why)
    suggestions: [{ id, text, rationale, own?, after?, audienceID? }],   // own: the user's text (edit); after: the number
                                           // of messages before it (it follows the reply that brought it); audienceID: a
                                           // rewrite side by side, the audience it is for (null: for everyone)
    chosenID,                              // suggestion previewed or kept
    audiences,                             // the names of the audiences its last rewrites were written for
    messages: [message],                   // below
    error?, createdAt, updatedAt,
  }],
  readings: [{                             // this page's last reading per saved audience, in Settings' order
    audienceID, state,                     // 'reading' | 'done' | 'failed'
    at,                                    // when it was answered (while reading: when it started)
    items: [{ field, text, status, explanation, anchor?, annotationID?, needID?, kind? }],
                                           // the checklist: field 'wants' | 'tasks' | 'objections'; status 'answered' |
                                           //   'partial' | 'missing'; anchor: the text that answers it; annotationID:
                                           //   the open item made of it (reading.open), while it exists; needID: a site
                                           //   need's reference; kind: the kind of page it belongs on
    findingIDs,                            // the annotations its findings made, while they exist
    error?, seconds?,
    history: [{ at, answered, total }],    // the readings it replaced, newest first
    compared?: { before: { at, answered, total }, after: { answered, total },
      improved: [{ needID?, text, from, to }], regressed: [...], unchanged },  // against the last of its history
  }],
  criteria: {                              // the acceptance criteria the accepted plans set for the open page; else null
    at,                                    // the last check (null: never checked)
    items: [{ id, text, needID?, page, from: { page, itemID }, met: true | false | null, quote? }],
  } | null,
  site: {                                  // the site view of the open page's origin
    state,                                 // 'none' (no site map) | 'idle' | 'reading' | 'done' | 'cancelled'
    progress: { done, failed, total } | null, running: [url], failures: [{ page, audienceID?, error }], started, at, error?,
    pages: [{ url, path, title, kind, audiences: [audienceID], read, at, here? }],
    audiences: [{ id, name, siteID, pages: [url], answered,   // pages: its columns; answered: needs answered somewhere
      needs: [{ id, field, text, answered: [url], cells: [{ url, status: 'answered' | 'partial' | 'missing' | null, explanation? }],
        routes: [{ url, title, from }], newPages: [{ title, decision }] }] }],
  },
  plan: {                                  // the open page's revision plan, once asked for; else null
    state,                                 // 'planning' | 'planned' | 'failed'
    at, seconds?, error?, sitePages,       // sitePages: the other pages of the site map it was made with
    items: [{ id, action, needs, target, targetTitle?, original?, anchored, text, targetText?, where?, reason,
      criteria: [{ needID, text, page }], conflict?, routed?, audiences, decision, annotationID? }],
                                           // action 'rewrite' | 'add' | 'cut' | 'link' | 'move'; target 'here', a URL or
                                           //   'new'; anchored: original is on the page; conflict: why the need is placed
                                           //   where it is; routed: the core made it a link; decision null | 'accepted' |
                                           //   'rejected'; annotationID: the annotation an accepted one made, while it exists
    newPages: [{ id, title, kind, audiences, outline, needs, criteria, reason, decision }],
  } | null,
  activeID: string | null,
  chat: {                                  // the page chat's open conversation
    id, messages: [message],               // below
    audienceID,                            // the audience it is held with; null: the editor
    conversations: [{ id, title, at, audienceID }],  // this page's conversations with a message, newest first;
                                           //   title: the first message, cut at 60 characters
    busy, error?,                          // busy while transcribing or asking; error: the last request failed
  },                                       //   (until the next message), or 'Nothing was heard.'
  recording: { state: 'idle' | 'recording' | 'transcribing', target: annotationID | 'page' | null },
  totals: { kept, open, pages },           // across every page reviewed
  exporting: 'idle' | 'building' | 'done' | 'failed',
}

message = {
  role: 'user' | 'model', text, at,
  spoken?,                                 // a user message: true when it is a clip's transcript
  annotations?,                            // a page chat's model message: the ids of the annotations its rewrites
                                           //   (or, with an audience, its note_gap calls) made
  proposed?,                               // true: the model said nothing, the text lists its proposals
  audiences?: [{ name, action, id?, chat?, changes? }],  // a model message: its audience calls ('define' | 'use' |
                                           //   'read' | 'talk' | 'update'); id once saved; chat: the conversation a
                                           //   'talk' opened; changes: an update's [{field, before, after}]
  sources?: [{ title, uri }],              // a model message: the web pages it was grounded on (search, URL context)
  thoughts?, seconds?,                     // a model message: the summary of its thinking, and the request's seconds
}
```

`recording.state` is `transcribing` from the end of a clip until its
transcript exists; then the message shows, and the conversation goes on
(`busy`, or the annotation's `asking`).

### Commands

| `type` | fields | what it does |
|---|---|---|
| `annotate` | `note?` | an annotation of the current selection or pick; with a note, it asks the model at once; it ends pick mode. A selection that does not fit (`fits` false) is refused: "Select one sentence, heading or paragraph." |
| `pick.start` / `pick.stop` | | pick mode on the page (`page.pick`); refused where the page has none |
| `select` / `deselect` | `id` | the active annotation; highlights its text in the page |
| `ask` | `id`, `text` | a message about one annotation; the model answers and may propose rewrites (one per active audience when several are) |
| `suggest` | `id` | more alternatives, no message (one more per active audience when several are) |
| `edit` | `id`, `text` | the user's own replacement, added as a suggestion and previewed |
| `preview` | `id`, `suggestionID` | the page shows that suggestion in place of the original |
| `keep` | `id` | the previewed suggestion is kept (its approval) |
| `undo` | `id` | the page shows the original again; back to `suggested` |
| `dismiss` / `reopen` / `delete` | `id` | |
| `note` | `id`, `text` | sets the note |
| `chat` | `text` | a message in the open conversation; the model may create annotations (`propose_rewrite`) |
| `chat.new` | | a new, empty conversation with the editor (none when the open one is that already) |
| `chat.open` | `id` | opens an earlier conversation of this page (an empty one only when it is held with an audience) |
| `talk` | `audienceID` | a new conversation with that audience (the open one when it is empty and held with it); resolves to its id |
| `record.start` / `record.stop` | `target` | push-to-talk: the clip is transcribed, and the transcript is the next message for `target`; an empty one is not sent ("Nothing was heard.") |
| `settings.save` | `apiKey?`, `rememberKey?`, `model?`, `thinking?`, `length?`, `tools?` (`{search?, url?, code?}`, merged), `voice?`, `audience?`, `audienceIDs?` | a new key is checked with models.list first: one Google refuses is not saved ("That key was not accepted by Google."); `voice` is the instructions ('' for the default); `audience` `{id?, name, description, knows?, wants?, tasks?, objections?}` creates or updates one; `audienceIDs` sets the open page's set (and the last set used) |
| `audiences.accept` / `audiences.dismiss` | | the page's audience suggestion becomes its set / the set in use becomes its set; refused with none |
| `settings.deleteAudience` | `id` | deletes an audience (it stops being active) |
| `settings.forgetKey` | | |
| `models.refresh` | | |
| `catalog.refresh` | | Reloads the current site's voice and audience indexes and the page's linked voice. Imports and updates site audiences with the existing merge rules, preserving local edits. Reports any fetch failure. |
| `review.clear` | | Clears saved review work on every page and reverts previews and kept edits on the open page. Preserves the key, settings, saved audiences and chosen audience sets. |
| `read` | `audienceIDs?` | reads the page as each audience (default: the active ones), side by side; settles when every reading has answered. An audience already reading is skipped ("Already reading as …" when all are); a failed reading is retried |
| `reading.show` | `audienceID`, `index` | highlights the text that answers a checklist item |
| `reading.open` | `audienceID`, `index` | makes a partial or missing item an open item (a page-level annotation of kind `missing`); resolves to its id |
| `plan` | | plans the page ("Revise page"); refused without a key, while planning, and before any reading or finding ("Read the page as an audience first."); settles when the plan answered, rejecting with its error |
| `plan.accept` / `plan.reject` | `id` | decides an item or a new page of the plan; an accepted rewrite, cut, add or link makes its annotation |
| `plan.acceptAll` | | accepts every item and new page not decided yet |
| `site.read` | `urls?` | reads the site's pages (those named, else every page of the site map with audiences) as their own audiences, in the background, at most three at a time, and checks each page's acceptance criteria; resolves to the jobs' count at once. Refused without a key, a site map or `fetchPage`, and while one runs |
| `site.cancel` | | stops the site reading: no job starts, the readings under way end and the ones they replaced are back |
| `site.open` | `url` | opens that page (`page.open`) |
| `verify` | | "Check changes": reads the open page again as the audiences it was read as (none read: those it links) and checks its criteria, as a site reading of one page |
| `export` | `scope: 'page' \| 'all'`, `to: 'download' \| 'clipboard'` | the kept changes, the open items, the checklist gaps not made into open items, and the accepted plan: criteria, tasks for other pages, proposed pages |

## Platform adapters (what each platform gives the core)

```js
page = {
  info(),                        // → { url, title, lang }
  context(),                     // → { headings: [text], text, links? }  (visible text, at most 20,000 characters;
                                 //   links [{text, href}], an href on the page's origin as its path)
  selection(),                   // → { text, anchor, fits? } | null   fits false: it spans blocks (p, li, h1-h6, td,
                                 //   blockquote, figcaption, dd, dt, a button's or a link's label) or is over 600 characters
  onSelection(fn),               // fn({ text, anchor, fits? } | null) when the selection changes
  locate(anchor),                // → boolean: the anchor's text is on the page
  anchor?(text),                 // → anchor | null: the first place text is on the page, with its context
                                 //   (the page chat's rewrites name text, not a selection); without it, a bare quote
  preview({ id, anchor, text, reveal? }), // replace the anchor's text with text, reversibly; → boolean. Refused
                                 //   (false) across blocks; the first Text node takes the text, the others lose
                                 //   only their selected part. reveal: scroll it to where the reader sees it
  revert({ id }),                // put the original back; → boolean
  highlight(anchor | null),      // outline the text and scroll it to where the reader sees it (a previewed one:
                                 //   its replacement), or clear
  onNavigate?(fn),               // optional: fn() when the panel follows another page (tab switch, navigation);
                                 // the reviewer ends the old page's actors and starts the new one's
  pick?(on),                     // pick mode on or off; → boolean (false: the page cannot). A pick is reported
                                 //   through onSelection and returned by selection(), like a selection
  onPickEnd?(fn),                // fn() when the page ended pick mode itself (Escape)
  purpose?(),                    // → { kind | null, audiences: [absolute URL] }: what the head's meta page-kind
                                 //   and link rel=audience (in order) say
  open?(url),                    // shows another page of the site: the widget navigates to it, the side panel
                                 //   activates a tab that shows it or opens one
}
anchor = { quote: { exact, prefix, suffix }, selector }   // W3C text quote + CSS path of the nearest element
credentials = { get(), set(key, { remember }), forget(), remembered() }
download(filename, bytes)        // Uint8Array
clipboard(text)
```

Only literal text is ever written into a page (`Text` nodes), never HTML
from the model.

## The platforms

- **Extension.** The reviewer runs in the side panel page. Its `page` is a
  proxy: `chrome.tabs.sendMessage` to the reviewed tab's content script
  (`{cw: 'page', method, args}`), injected with `chrome.scripting` where the
  manifest's did not run (a tab opened before the extension loaded); the
  content script sends `{cw: 'selection'}` back, and `{cw: 'pick', on:
  false}` when Escape ends pick mode in the page; a tab the panel leaves
  while picking is told to stop. The panel follows its
  window's active tab and that tab's loads (`onNavigate`); `?tab=<id>` binds
  it to one tab (the tests open it so). Host permissions are every http(s)
  page: one user, no per-site prompts. On a page no content script can
  enter (chrome://), the adapter answers empty and the panel stays usable.
- **Microphone in the side panel.** Chrome shows no permission prompt in a
  side panel, so `getUserMedia` there fails until the extension's origin
  holds the grant. The panel's recorder checks
  `navigator.permissions.query({name: 'microphone'})`; unless it is
  `granted`, it opens `mic.html` in a tab, which asks (the prompt shows
  there) and closes itself; the next press records in the panel.
- **Widget.** `embed.js`, loaded by the site's pages on a device whose
  `localStorage['tinyactors-copywriter']` is `on` (set at /copywriter/).
  It boots the reviewer at once, so kept changes show again before the
  sheet opens. A tap on the sheet clears the page's selection on a phone,
  so the adapter keeps the last non-empty one while the last press was on
  the widget; `page.selection()` uses it up. "Where the reader sees it"
  is the DOM adapter's `band()`: above the sheet, which a preview or a
  highlight lowers to its half height first, and left of the drawer,
  below a sticky header; the extension's content script has no band and
  scrolls the text to the viewport's middle.  While the sheet is open on a phone, the widget's host
  adds half a viewport of room after the page, so its last lines can
  scroll up above the sheet. The launcher (44 px) steps aside while the
  page scrolls down and comes back when it scrolls up or stops; with a
  selection that fits it stays, and a tap opens the sheet on a new
  annotation of it.

## Actors and processors

`charts/maintenance.scxml` serializes catalog refresh and review clearing.
The `catalog` processor refreshes the current site's metadata. A clear
first empties the review stores in one transaction, then the `review`
processor terminates old actors and resets the panel. An IndexedDB store
opened in an older tab cannot recreate cleared records. The chart tests
drive each outcome through stand-in processors, including replies to old
requests.

Charts in `charts/`, one actor per annotation, one for the page chat's
open conversation, one per reading of the page as an audience
(`charts/reading.scxml`: reading → done or failed, retry; its header
draws the flow), and one for the open page's audiences
(`charts/audiences.scxml`: the page's set, and the one suggestion asked
of the model for a page with none: unset → suggesting → suggested →
set; `model` answers its `suggest {url}` with `model.audiences
{audienceIDs}`; a page that links site audiences is spawned with them as
`linked` and they are its set, `from: 'site'`, until the reviewer chooses
one, `from: 'user'`, and it is never asked), and one for the open page's
revision plan (`charts/plan.scxml`: idle → planning → planned, failed;
`model` answers its `plan {page}` with `model.plan {items, newPages,
sitePages}`; `accept`, `reject` and `acceptAll` decide items, an accepted
rewrite, cut, add or link spawning an annotation of source `plan` whose
`plan` names the item, its needs and criteria; a re-plan keeps the decided
items; its header draws the flow), and one per reading of the site
(`charts/site.scxml`: running → done, cancelled; the core gives it its
jobs, each a reading actor's spawn or a page's criteria check; it spawns
at most `concurrency` at a time, each reading telling it
`reading.finished`, and sends `model` a `criteria {page, criteria,
coordinator}`, answered by name with `model.criteria {page, results}`,
whose results go to `ui` and `store` as a `check`; `cancel` tells the
readings under way to `cancel`). A reading's checklist items
of a site audience carry `needID` (`audience.need`) and `kind` (the kind
of page the need belongs on); a finding about one carries its `needID`, and so does an open item
made of a gap. An annotation's `ask` and `suggest` carry the page's
active audiences; with two or more (and no finding) its rewrite request
is per audience (`request.audienceIDs`) and each suggestion keeps the
reply's `audienceID` (null: for everyone); its header says how. A conversation is held with the editor or with an
audience (`charts/conversation.scxml`, its `audienceID`; the header draws
the flow): its mode, set when it starts, decides the model request
(`chat` for the editor, `talk` for the reader) and so the tools.
Actors reach the world only through `<send type="...">` to I/O processors
the core registers: `page`, `model`, `store`, `ui`, `settings` (the
audiences the model defines or chooses: it saves them and answers
`audience.saved {ids: {name: id}}` or `audience.refused {message}`),
and `spawn` (the
package's `Spawner`: the conversation actor spawns an annotation actor for each
`propose_rewrite` of the page chat that names `original_text`). When the
model answers the page chat with function calls only, the `model`
processor sends their results back once (the model's turn as it came,
then a `functionResponse` per call) and takes the words of that second
answer; failing that, the message lists the proposals (`proposed`). A processor
answers with an event (`model.reply`, `model.error`, `page.located`,
`page.previewed`, ...) or fails the send (`error.communication`). Each
chart's header comment lists its sends and answers. The UI is never called
by a chart directly: a chart sends its datamodel to `ui` and the core folds
it into ViewState; it sends the same record to `store`, and an actor is
restored from it (`state` names where it was; a kept one previews its text
again). The audio of a clip never enters a chart: the core keeps it under
an id the `ask` or `chat` event carries; the actor goes to `transcribing`
and sends `model` a `transcribe` of that id, which answers
`model.transcript {text}`.

The model's tools (`src/core/gemini.mjs`, `FUNCTIONS`): `propose_rewrite
{original_text?, replacement, rationale, audience?}` (`audience` only in a
per-audience request: its name, or `everyone`), `set_note {note}`,
`define_audience {name, description, knows?, wants?, tasks?, objections?,
use?}` (create or update by name; `use: true` makes it active) and
`use_audiences {names}` (the active ones), `read_as {audience}` (the
`model` processor plans the reading; the conversation spawns it) and
`talk_to {audience}` (the `model` processor names the new conversation;
the conversation spawns it with `from`, and the core opens it when it
first reports and ends the one that opened it). A conversation held with
an audience sends `model` a `talk {page, audienceID, messages}` and asks
with `TALK_FUNCTIONS` only: `update_audience` and `note_gap` (`reading`
reads them as `updates` and `gaps`); the reply's `audiences` are
`{action: 'update', id, name, fields, changes}`, which go to `settings`. A
reply's audience calls go from the actor to `settings`; a reply of
audience calls only says what was saved. A reading asks with
`READING_FUNCTIONS` only: `report_finding {kind, original_text?, need,
explanation, replacement?, section?, item?}` and `report_coverage {item, status,
answer_text?, explanation, kind}` (`readingOf` reads them); the reading actor
sends `model` a `read {page, audienceID}`, answered `model.reading
{items, findings, thoughts?, seconds?}` with the findings' anchors and
the items' found, at most `MAX_FINDINGS`. A page's suggestion asks with
`SUGGEST_FUNCTIONS` only (`page_audiences {names}`, `suggestedNames`
reads it). A plan asks with `PLAN_FUNCTIONS` only (`plan_item`,
`new_page`; `planOf` reads and routes them): the plan actor sends `model`
a `plan {page}`, answered `model.plan {items, newPages, sitePages,
thoughts?, seconds?}` with each item's `original_text` anchored.

`src/core/charts.mjs` is generated by `mise run charts` from
`charts/*.scxml` and `spec/work-packet.xsd` (string constants, so the
bundle needs no loader and Node.js no bundler); `test/charts.test.mjs`
fails when it is stale. Import `@tinyactors/wasm/init` (the core calls
`init(wasmURL)`), so a bundler need not place the module.

## Tests

`mise run test`: installs the locked dependencies when `node_modules` is
missing (`npm ci`; `playwright` is a pinned devDependency), then node tests of
the charts and core against a fake page and a fake Gemini (`test/*.test.mjs`),
then Playwright driving the built extension (load unpacked, side panel page
opened as a tab against a fixture page) and the widget on a fixture page, with
Gemini answered by `page.route`. Chromium is the pre-installed
`/opt/pw-browsers/chromium` (`PLAYWRIGHT_CHROMIUM`) when present, else
`node_modules/.bin/playwright install chromium` fetches the version Playwright
asks for. Then `mise run check-acronyms` at the root.

## Deploying

`website`'s build copies `copywriter/dist/site/` to `/copywriter/`
(`mise run build` here first). `cd ../website && mise run deploy` puts it on
www.tinyactors.dev. Deploy every change you push.
