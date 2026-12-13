# tinyactors news for Obsidian

An Obsidian plugin for writing tinyactors.dev's news as notes and publishing
them through tinyactors-support's news API, signed in with GitHub. Only a
maintainer of tinyactors-dev/tinyactors may publish; the server decides.

## Install

On a phone, or anywhere without a checkout, open
`https://mcp.tinyactors.dev/obsidian/`: it lists the files a vault needs
and gives one command, run in the vault's folder, that puts them there:

```sh
curl -fsSL https://mcp.tinyactors.dev/obsidian/install.sh | sh
```

On an iPhone, run it in a-Shell after `pickFolder` (the Files app hides
`.obsidian`); on Android, in Termux, or move the downloaded files with a file
manager.

From a checkout, on a desktop:

```sh
tinyactors-support/obsidian/install.sh ~/path/to/vault
```

It builds the plugin (`npm ci`, then `node build.mjs`, with the node of the
root `mise.toml`). Then it copies `dist/plugin/` into
`<vault>/.obsidian/plugins/tinyactors-news/` and the rescue plugin into
`tinyactors-news-rescue/`. Your settings (`data.json`) are kept. Then turn
on "tinyactors news" in Settings → Community plugins. After that the plugin
updates itself from the server.

On a phone or a second computer, Obsidian Sync copies `main.js`,
`manifest.json`, `styles.css` and `data.json`, and nothing else. On its
first start the plugin fetches the other files of the server's latest
release, checks each against its SHA-256, and reloads.

## Sign in

Run **Sign in** (command palette, or Settings → tinyactors news). The browser
opens tinyactors-support's `/authorize` and you sign in with GitHub. The
server then sends the browser to `/obsidian/callback`, and that page hands
the code back to Obsidian at `obsidian://tinyactors-news`. This is OAuth 2.1
with PKCE: the code is no use without the verifier, which only the plugin
holds. The plugin's client ID is its metadata document,
`https://mcp.tinyactors.dev/obsidian/client.json`.

The access token and the refresh token are kept in Obsidian's secret
storage, and a copy in the app's local storage for the vault (on the device,
never in the vault and never synced), since a phone was found signed out
after every restart with the secret storage alone. The plugin refreshes them before they expire,
and once more when the server answers 401. Refreshes are made one at a time:
the server rotates the refresh token and revokes the grant if an old one is
used again. The settings say who is signed in. **Sign out** forgets both
tokens.

## Commands

| Command | What it does |
|---|---|
| New news post | Asks for a title and a description. Makes `<news folder>/<Title>.md` with front matter `title`, `description`, `slug`, `draft: true`, and asks first if the server already has that slug. |
| New news post on tinyscript.tinyactors.dev | The same, in `<news folder>/tinyscript/`. |
| Open news panel | Opens the news panel in the right sidebar (below). Also in the ribbon. |
| Publish current note | Sends the note's images, then the draft, then publishes that revision, then watches the website build until the post is live, and opens the news panel to show how it goes. Also in the ribbon, in a news note's file menu and in the panel. |
| Stop publishing current note | Cancels a publication on its way. Before the publish is sent, the post on the site stays as it was; after, the server may have taken it, its build goes on, the post may still go live, and Unpublish takes it off. |
| Unpublish current note | After a confirmation, takes the post off the site. The draft stays on the server, and the note is not changed. |
| Open current note on the site | Opens `https://tinyactors.dev/news/<slug>/`, or the post's page on its own site. |
| Import posts from the site | Makes a note, and downloads the images, for every post on the server that the vault does not have. It never overwrites a note. |
| Insert image | Inserts an image from the device or the vault, with the alt text it asks for, as `![[image|alt]]` on a line of its own. |
| Set share image | Sets `share_image` in the front matter: the picture (png, jpeg or webp) a shared link shows. |
| Set mood image | Sets `mood_image` in the front matter: a picture drawn behind the post on the site, the post on paper above it. The post need not show it; it is sent with the post's images. |
| Sign in, Sign out | Above. |
| Check for a new version of this plugin, Go back to the previous version | The updater, below. |

The settings hold the news folder (`News` by default), the site, the
server, who is signed in, and the plugin's versions.

**The folder names the site.** A note in `<news folder>/tinyscript/` is a
post on tinyscript.tinyactors.dev; every other note in the news folder is a
post on tinyactors.dev. The server knows the post as `tinyscript.<slug>`
(the slug alone on tinyactors.dev), and its front matter keeps the slug
alone. Import puts each post in its site's folder.

## The news panel

A view in the right sidebar (a drawer on a phone) that follows the note
open in the editor and shows, for a news note:

- the post's slug, its state as the server reports it (draft, publishing,
  published, failed, unpublishing), and what the publication on its way
  from this device is doing, step by step as it happens: checking the
  sign-in, reading the note, starting the publisher (slow the first time
  on a phone: it loads the WebAssembly module and compiles the chart),
  writing the publication down, uploading each image ("uploading
  1000041456.jpg (1/2, 3.4 MB)", with a progress bar under it,
  "1000041456.jpg (1/2) 120 of 387 KB"), saving the draft, asking to
  publish, trying again after a failure, watching the build. An image goes
  in 64 KiB pieces, each its own request, and the bar moves as the server
  takes each: Obsidian's HTTP request reports no bytes sent within one.
  While the server builds, the panel reads the post's state every 8
  seconds until it settles;
- the last problems, each a row: tapping "line N: …" opens the note with
  the cursor on that line. The server counts lines in the Markdown it was
  sent; the panel turns them into the note's lines;
- the link to the live post, once it is on the site;
- the share preview: the card a chat or a social site draws for the
  post's link, and what to fix. While the panel shows the note, the draft
  is saved to the server as you type (saved, never published) 1.5 s after
  the last change: first the images the server does not hold with that
  name and size (its body's, the share image and the mood image), one at
  a time, each shown with its progress bar as it goes, in pieces as a
  publication sends them, then the Markdown; the answer's problems
  and preview are shown. One save runs at a time, and a change during it
  saves once more after it; none while the note is being published or the
  server builds it. While a publication of the note is on its way, the
  server's "… is not uploaded" problems are not shown: the publication
  uploads those images; they come back if the post, read again after it,
  still says so. The Refresh button asks the server for the preview
  again;
- Publish, Stop, Unpublish and Reload, or Sign in when signed out.

Notices only point at it ("Publishing… see the news panel", "2 problems,
see the news panel"). The panel decides nothing: `src/panel.js` makes its
model from the server's post and the publication actor's progress, and
`test/panel.test.mjs` checks it.

## How a note becomes a post

`src/core.js` turns the note into the Markdown the server takes
(`prepare`). It changes nothing in the vault.

- **Front matter.** `title`, `description` (required), `share_image`, `mood_image`,
  `draft`. Every post is of the site's page kind news, which people write:
  no limits on the words of a heading or the sentences of a paragraph. A
  `kind` an older note has stays in the vault and is not sent. The slug is `slug` if it is set,
  else the note's name made into a slug. The slug is the post's address,
  `/news/<slug>/`, and goes in the request's URL, not in the post. A leading
  `# Heading` is the title when there is no `title`, and is removed.
- **Images.** `![[picture.png|alt text]]` becomes `![alt text](picture.png)`,
  and the file is sent as `PUT /api/news/<slug>/images/picture.png`. Every
  image needs alt text. Only png, jpeg and webp, at most 5 MB each, and
  svg drawings, at most 512 KB, which the site writes into the page in its
  colors (website/docs/news-markdown.md, "Drawings").
  Images on other sites are refused, and so are two images with the same
  name.
- **Links.** A link to another note in the news folder becomes a link to
  its post, `/news/<its slug>/`, or its whole URL when the post is on the
  other site. A link to any other note becomes plain text.
- Every problem is listed with its line, and nothing is sent until there
  are none.

Then a **publication actor** (`charts/publication.scxml`) takes it over. It
is named `publication.<slug>`:

1. each image in pieces: `POST /api/news/<slug>/images/<name>` `{type,
   size, sha256}` opens its signed slot and answers the bytes the server
   holds of it already, then `PUT <slot>&offset=N` sends 64 KiB from
   there, piece after piece, until the server has them all (the same
   bytes again change nothing);
2. `PUT /api/news/<slug>` with the Markdown. The server answers the draft's
   revision and its problems. A draft with problems is not published;
3. `POST /api/news/<slug>/publish {revision}`. The server answers 202 and
   builds and deploys the website, or 200 if that revision is live already;
4. `GET /api/news/<slug>` now and then (5 s at first, then up to every
   30 s) until the post's state is `published` at that revision, or
   `failed` with the build's problems.

A request may take a minute; an image a minute from its last piece the
server took, so a slow uplink that keeps moving is never cut off. A request
that gets no answer, times out, or gets 408, 425, 429 or 5xx is sent again
after 2 s, 4 s, 8 s and so on, at most five minutes apart; an image's next
attempt resumes from the bytes the server holds, and the backoff starts
again from 2 s after any piece that went through. It is
sent at once when the device comes back online. The actor gives up after a
day. Any other 4xx is a refusal and ends the publication with the server's
reason. If Obsidian closes during a publication, the note is published
again from where it is now on the next start (the outbox in `data.json`).

The **login actor** (`charts/login.scxml`) holds the sign-in, the refresh
timer and the queue of requests waiting for a fresh token. The **updater**
(`charts/updater.scxml`) checks `/obsidian/latest.json`. It fetches each
changed file from `/obsidian/files/<sha256>`, checks its hash, keeps the
versions it replaced in `versions/`, and can go back to one of them. If the
plugin is too broken to go back by itself, turn on the rescue plugin and
run "Put back an earlier version of tinyactors news". Each chart's comments
give the decisions it makes and why. All three run on @tinyactors/wasm's
`"ecmascript"` datamodel (QuickJS).

## What the server serves at /obsidian/

`node build.mjs [--server https://mcp.tinyactors.dev]` writes `dist/`.
tinyactors-support serves it at `/obsidian/`:

| Path | What |
|---|---|
| `plugin/` | the plugin's folder: `main.js` (src/ and @tinyactors/wasm in one CommonJS file), `tinyactors.wasm`, `login.scxml`, `publication.scxml`, `updater.scxml`, `manifest.json`, `styles.css`, `release.json` |
| `latest.json` | the latest release: `{version, commit, date, message, files: {name: {sha256, bytes}}}` (the same as `plugin/release.json`) |
| `files/<sha256>` | each file of a release under its hash, which the updater fetches and checks |
| `rescue/` | the rescue plugin: `main.js`, `manifest.json` |
| `client.json` | the OAuth client metadata document. Its URL is the client ID. |
| `callback.html` | served at `/obsidian/callback`, the redirect URI. It opens `obsidian://tinyactors-news?code=…&state=…`. |

The version is the first 12 hex digits of the SHA-256 of the file list.
Keep earlier releases' `files/` beside the new ones: a device updates from
whatever version it has.

## Tests

```sh
cd tinyactors-support/obsidian && npm ci && node --test test/*.test.mjs
```

`mise run test` in tinyactors-support runs them too. They use a stand-in
`obsidian` module (`test/harness.mjs`):

- `prepare.test.mjs`: notes to posts, and the import back;
- `publication.test.mjs`: the publication chart against a stand-in API on a
  simulated clock: retries, backoff, late answers, refusals, give-up,
  cancel;
- `login.test.mjs`: the PKCE sign-in, refresh and whoami against
  tinyactors-support's own server, with its stand-in GitHub login
  (`SUPPORT_DIR` points at another checkout of the server);
- `updater.test.mjs`: updates, kept versions, going back, a hash that does
  not match;
- `build.test.mjs`: `dist/`'s layout and hashes, and the bundle loading and
  registering its commands.
