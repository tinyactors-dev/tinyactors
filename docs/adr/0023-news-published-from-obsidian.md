# ADR 0023: News on tinyactors.dev, written in Obsidian, published through tinyactors-support

**Status:** Accepted (2026-12-04). The maintainer asked for a news section
and an Obsidian plugin that publishes to it through tinyactors-support, and
chose, when asked: the support VM builds and deploys the website itself;
Markdown in Obsidian becomes the site's XML at publish; done means /news on
the site, the support API with its MCP tools, and the Obsidian plugin (an
MCP App preview later).
**Date:** 2026-12-04

## Whom it serves first, and who pays

Following [docs/roles.md](../roles.md):

- **First, the maintainers:** they write in Obsidian and should publish a
  post, its images and its share card without a pull request, a local
  toolchain or a cloud session; an agent should be able to draft and edit
  the same posts over MCP.
- **Then the application developer and the operator,** who read news:
  each release as an entry, with what changed and how to upgrade, and an
  essay when there is something to tell; one Atom feed.
- **Then the binding authors:** tinyactors-support's news actors and the
  plugin's actors are the first application on `@tinyactors/node` 0.5.0
  (core 0.6.0) and `@tinyactors/wasm` 0.5.0 to lean on the `"ecmascript"`
  datamodel (QuickJS), in a server and in Obsidian. What they find wanting
  is a request to core or an issue on tinyactors-support, never a
  workaround.
- **Who pays:** nothing per event or per actor in core or the bindings.
  The website gets a page kind and a build step (release entries); the
  support server gets a processor that writes, builds, commits and deploys
  the website, the website's toolchain on its VM, a Cloudflare token, and
  the GitHub App's permission to write contents; a new client (the plugin)
  to keep working.
- **Out of scope:** comments, a newsletter, scheduled publishing, posts by
  people who do not maintain `tinyactors-dev/tinyactors`, an MCP App
  preview (later), the Obsidian community plugin directory.

## Context

1. The website has a blog with no posts: `/blog/` lists every page whose
   hero has a `<published>` date and an `<author>`, and the build writes
   `/blog/feed.xml` (`schema/site.xsd`, `published`, `posts`). Its one
   post was removed (`/blog/workers/` redirects to the Workers guide).
2. The changelog page renders every component's `CHANGELOG.md` with its
   own Atom feed, `/changelog/feed.xml`.
3. tinyactors-support already signs people in with GitHub (OAuth 2.1 with
   PKCE, dynamic registration and client metadata documents, redirects to
   `https` or loopback `http` only), knows who maintains which
   repository (`maintainerOf`), opens signed upload slots
   (`attach_file`), and runs its charts on the `"node"` datamodel on
   `@tinyactors/node` 0.4.0.
4. dhamidi/dariohamidi.com publishes from Obsidian already: a plugin whose
   publications are actors (`charts/publication.scxml`, on
   `@tinyactors/wasm` with QuickJS), retried with backoff and resumed
   after a restart; a share preview by the site's rules; image upload;
   self-update from `/obsidian/latest.json` with hashed files and a
   rescue plugin. It is the skeleton this plugin is copied from.
5. Rivet runs one stream for releases and essays, tagged by kind, with an
   RSS feed; Stately has one blog whose changelog posts stopped in 2024
   (research of 2026-12-04, in the conversation that led here). A stream
   that releases alone keep alive does not go quiet.

## Decision

1. **`/news/` replaces `/blog/`.** One stream, newest first, of two kinds
   of entry:
   - **posts:** pages in `website/content/news/<slug>.xml`, served at
     `/news/<slug>/`, as the blog's posts were (a hero with `published`
     and `author`);
   - **releases:** one entry per release of a component, made by the
     build from that release's section of its `CHANGELOG.md`: its title
     (`<component> <version>`), its date, the section's summary, linking
     to its anchor on `/changelog/`. Nobody writes them.

   The build writes `/news/feed.xml` with both kinds; `/changelog/feed.xml`
   stays. `/blog/` and `/blog/feed.xml` redirect (`MOVED`), and
   `published-urls.txt` gains the new paths. The header's Blog link
   becomes News.
2. **A post's images** are `website/content/images/news/<slug>/<name>`
   (png, jpg or webp), each with its alt text; a post's share image is
   one of them, or the site's default card. (Amended 2026-12-04, the
   maintainer: setting a share image should "just work": a share image
   the post does not show is uploaded and written with its images, its
   alt the post's title.) (Amended 2026-12-04: a post
   may also name a mood image, front matter `mood_image`, `<mood>` in
   the site's XML: an image of its directory, without alt text, that the
   post need not show, drawn behind the page with the post on paper above
   it. The maintainer: "I would like the option to specify a
   background/mood image per news post", made by hand for now. It is the
   one exception to the design system's flat-paper backgrounds.)
3. **Markdown becomes the site's XML at publish, in tinyactors-support**
   (`lib/news/`), one total, deterministic conversion over the subset the
   site's schema can say. Front matter: `title`, `description`, `slug`
   (else from the file name), `share_image`, `draft`. (Amended
   2026-12-04: `kind` is gone from the front matter. Every post is of the
   site's sixth page kind, `news`, and only a post is; news has no limits
   on the words of a heading or the sentences of a paragraph, since people
   write it. The maintainer: "Add a new type, news, instead, without the
   strict limits. The limits are for LLMs, not humans." A note that still
   has `kind` is converted as if it had none.) The body: `##` headings are
   sections (their id from the heading, kept once published), paragraphs
   are passages, fenced code is a `code` block with its language, an
   image is a figure, links, inline code and emphasis as the schema has
   them. What cannot be said is refused, every problem at once, with its
   line, before anything is written. The website's build, run on the
   result, is the last check: the schema's rules (a heading with words,
   a source for a claim; amended 2026-12-04: no counts of words or
   sentences in news) refuse a post the way they refuse any page, and that refusal is reported to the
   writer with its line.
4. **A post is an actor in tinyactors-support, on the `"ecmascript"`
   datamodel.** The support server upgrades to `@tinyactors/node` 0.5.0
   (its other charts stay on `"node"`; the host registers both). The
   `newsroom` actor, a collection, spawns `post.<slug>` actors; a post
   holds its draft (the Markdown, its images' names and hashes), its
   published revision and its state (`draft`, `publishing`, `published`,
   `failed`, `unpublishing`). One `press` actor builds and deploys: it
   takes the posts asking to be published or removed, one build at a
   time, folding what arrived meanwhile into the next, and answers each
   post with the result. The charts make no I/O; the processors do:
   `site` (the VM's checkout of `tinyactors-dev/tinyactors`: write the
   files, `mise run build` in `website/`, commit on `main` with the
   writer as the commit's author and a `feat(website):` subject, push
   through the GitHub App, `mise run deploy` with the Cloudflare token
   from the VM's secrets, then fetch the live page). A push the remote
   refuses rebases once and tries again; a failed build or deploy leaves
   `main` as it was (nothing pushed) or, once pushed, retries the deploy.
5. **Only maintainers of `tinyactors-dev/tinyactors` write news**
   (`maintainerOf`); anyone reads published posts.
6. **The API.** Over HTTP with the support server's bearer tokens, and
   the same operations as MCP tools (`access: 'maintainer'`, read tools
   `anyone`):

   | HTTP | MCP tool | What |
   |---|---|---|
   | `GET /api/news` | `list_news` | every post: slug, title, description, state, published, updated, URL, revision |
   | `GET /api/news/:slug` | `get_news` | the post's Markdown, images, state, last problems |
   | `PUT /api/news/:slug` (Markdown) | `save_news` | the draft; answers its problems and its share preview; idempotent |
   | `PUT /api/news/:slug/images/:name` (bytes) | `upload_news_image` (a signed slot, as `attach_file`) | an image, at most 5 MB, png, jpeg or webp; idempotent by hash |
   | `POST /api/news/:slug/publish` `{revision}` | `publish_news` | publish that revision; 202, then the state says how it went |
   | `DELETE /api/news/:slug` | `unpublish_news` | take it off the site (the build deploys without it); the draft stays |
   | `GET /api/news/:slug/preview` | `preview_news` | the share card by the site's rules: title, description, image, URL, and what to fix |

   Revisions are the hash of the Markdown and its images, so a publish
   names what the writer saw, and publishing what is live answers
   "already published".
   (Amended 2026-12-04: a phone on a plane's Starlink never finished a
   387 KB image in one `PUT`, so an image's signed slot also takes its
   bytes in pieces. The maintainer: "For the upload I'd like a progress
   bar and successful data packets to reset the timeout timer".
   `POST /api/news/:slug/images/:name` `{type, size, sha256}` opens the
   slot over HTTP, as `upload_news_image` does; `PUT <uploadURL>&offset=N`
   sends the bytes from N, answered `upload.received` `{received, size}`
   until they reach the declared size, then checked and saved as a whole
   `PUT`; a piece that does not start where the held bytes end, or
   differs from them, is 409 with `received`; a piece sent again after
   its answer was lost changes nothing; opening the slot again answers
   `received` too, which is how a client resumes. The server holds the bytes by the image (the post, name,
   type, size, hash and signer, so a new slot resumes them), in memory,
   until the last slot that sent them expires. The plugin sends 64 KiB
   pieces; each answered piece restarts its minute.)
7. **The Obsidian plugin lives in `tinyactors-support/obsidian/`,** copied
   from dariohamidi.com's and adjusted: built by the support server's
   deploy, served at `https://mcp.tinyactors.dev/obsidian/` with
   `latest.json` and hashed files, updating itself, with its rescue
   plugin. Its actors run on `@tinyactors/wasm` 0.5.0 on the
   `"ecmascript"` datamodel: a publication per note (images, then the
   draft, then the publish, retried with backoff, resumed after a
   restart), the updater, and the login.
8. **The plugin signs in with GitHub through tinyactors-support:** OAuth
   2.1 with PKCE, its client id a metadata document at
   `https://mcp.tinyactors.dev/obsidian/client.json` whose redirect is
   `https://mcp.tinyactors.dev/obsidian/callback`, a page that hands the
   code to `obsidian://tinyactors-news` (Obsidian's protocol handler), so
   it works on desktop and mobile and the server accepts no new kind of
   redirect. The access and refresh tokens are kept in Obsidian's secret
   storage, never in the vault. (Amended 2026-12-04: a phone was signed
   out after every restart, so the plugin also keeps them in the app's
   local storage for the vault, on the device and never synced, writes
   both, prefers that copy when the two differ, and forgets both.)
9. **The plugin's commands:** new news post, publish current note,
   unpublish, open on the site, import posts from the site, insert image,
   set share image, show share preview (the server's `preview`, updated
   as you type), sign in and sign out.

**Amended (2026-12-05), with tinyscript.tinyactors.dev:** news is
published to every site of the website kit, chosen in the vault by the
note's folder: `News/tinyscript/` is tinyscript's, the rest of `News/` is
tinyactors.dev's. One plugin and one server publish to all of them. A
post's key is its slug on tinyactors.dev, so existing posts keep their
keys, and `<site>.<slug>` on another site; slugs have no dot, so the two
never collide. The press builds each site a post touches in its own
directory (`website/sites/<site>/`) and deploys the sites the commit
changed.

## Consequences

- A post is published in about the time of one website build and deploy,
  plus the push; two posts published together share a build.
- The VM holds a second deploy path for the website besides the
  maintainer's sessions; both deploy `origin/main` rebased, so neither
  rolls back the other's work.
- The GitHub App needs **Contents: write** on `tinyactors-dev/tinyactors`
  and the VM a Cloudflare token: the maintainer grants both.
- Gaps the `"ecmascript"` datamodel shows under this load are filed on
  tinyactors-support (`report_issue`) or as requests to core.
