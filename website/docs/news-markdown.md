# A news post as the site's XML

What a post of `/news/` is on disk, element by element, so that a
program can write one: tinyactors-support's Markdown converter
(`lib/news/`, ADR 0023, decision 3) writes exactly this. The schema
(`kit/schema/site.xsd`) is the authority; this document says which of its
elements a post uses, in which order, with which limits, and how each
comes from Markdown. A post that follows it validates and builds.

The example, `kit/test/news/hibernating-carts.xml`, is a whole post that
validates, and `mise run test` builds the site with it (never
publishes it): its images are in `kit/test/images/news/hibernating-carts/`
and its author's portrait in `kit/test/images/`. Its Markdown is at the end
of this document.

## Where the files go

For a post whose slug is `NAME` (`[a-z0-9]+(-[a-z0-9]+)*`: lowercase
letters and digits, words joined by one hyphen):

| File | What |
|---|---|
| `website/content/news/NAME.xml` | the post. The build reads every `*.xml` there (site.xml's `<posts src="news/"/>`); nothing lists it. |
| `website/content/images/news/NAME/IMAGE.png` (`.jpg`, `.webp`, `.svg`) | its images, served at `/assets/images/news/NAME/IMAGE.png`. `IMAGE` is `[a-z0-9-]+`; the extension is `png`, `jpg` (a JPEG uploaded as `.jpeg` is saved as `.jpg`), `webp` or `svg` (a drawing, written into the page), lowercase. |
| `website/content/images/LOGIN.jpg` (`.png`, `.webp`) | the author's portrait, below. |
| `website/published-urls.txt` | gains the line `/news/NAME/` when the post is first published (append only; `mise run test` fails without it). |

The post is served at `/news/NAME/`, its Markdown at
`/news/NAME/index.md`; the news page (`/news/`) and its feed
(`/news/feed.xml`) list it by its date, newest first, among the
releases. A post taken off the site (its file and its images deleted)
keeps its line in `published-urls.txt`, and the build redirects its path
to `/news/` (`mise/website.rb`, `redirects!`): unpublishing needs no
other change.

## The document

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!-- Generated from NAME.md by tinyactors-support (lib/news/). Do not edit: publish the note again. -->
<page xmlns="https://www.tinyactors.dev/ns/site" id="news-NAME" path="/news/NAME/">
  <title>…</title>
  <description>…</description>
  <purpose kind="news" for="tech-lead agent-platform workflow-tester"/>
  <share src="../images/news/NAME/IMAGE.png"/>          <!-- optional -->
  <mood src="../images/news/NAME/IMAGE.jpg"/>           <!-- optional -->
  <hero>
    <headline>…</headline>
    <lede>…</lede>
    <author src="../images/LOGIN.jpg" href="https://github.com/LOGIN">Name</author>
    <published>YYYY-MM-DD</published>
  </hero>
  <section id="…">
    <heading>…</heading>
    <!-- blocks: passage, code, image, list -->
  </section>
  <!-- more sections -->
</page>
```

The elements come in exactly this order. Everything is in the namespace
`https://www.tinyactors.dev/ns/site`, declared once on `<page>`. The
file is UTF-8 with the XML declaration; indentation is free. Escape
`&`, `<` and `>` in text and `"` in attributes (`&amp;`, `&lt;`,
`&gt;`, `&quot;`).

### `<page>`

| Attribute | Value |
|---|---|
| `id` | `news-NAME` (an `xs:ID`, unique among the site's pages; the build stops at a duplicate) |
| `path` | `/news/NAME/` |

The build stops at a post whose path is not under `/news/`.

### `<title>`

Front matter `title`, as plain text on one line: the browser tab, the
feed's entry and the share card. No markup.

### `<description>`

Front matter `description`: plain text, at most 200 characters, ending
with `.`, `!` or `?` (the type `sentence`). One or two sentences; it
is the post's summary on `/news/`, in the feed, in search results and
on the share card. No markup. Required: a note without one is refused.

### `<purpose>`

`kind` is always `news`: every post is of kind news, and only a post
(a page with a `published` date under `/news/`) may be; the schema
refuses either the other way. A note has no `kind` in its front matter
(the converter ignores one an older note still has).
`for` is always `tech-lead agent-platform workflow-tester` (audience ids
of `content/site.xml`; the build stops at one it does not define).

### `<share>` (optional)

Front matter `share_image`, an image name of the post (`IMAGE.png`):
`<share src="../images/news/NAME/IMAGE.png"/>`. When it is the `src` of
one of the post's `<image>` blocks, the card takes that block's `alt`.
A picture for the card alone, which the post does not show, is uploaded
and written with the post's images, and says what it shows itself:
`<share src="../images/news/NAME/IMAGE.png" alt="TITLE"/>`, its alt the
post's title (the schema refuses a share the post does not show without
an `alt`). The page then has `og:image`, `og:image:alt`,
`twitter:card` `summary_large_image` and `twitter:image`, all at
`https://tinyactors.dev/assets/images/news/NAME/IMAGE.png`. Without it
the post is shared with its title and description alone: the site has
no default card image. A share image of 1200 × 630 pixels is what the
cards show uncropped.

### `<mood>` (optional)

Front matter `mood_image`, an image name of the post (`IMAGE.jpg`):
`<mood src="../images/news/NAME/IMAGE.jpg"/>`, an image the writer chose
to set the post's tone. The page draws it at 30% strength behind
everything, filling the window, and lays the post on it as a sheet of
see-through paper, frosted (translucent, the image blurred behind it),
so it shines gently through the whole post and the text stays legible. A reader whose system asks for less
transparency gets opaque paper. It is decoration, so it has no
alt text (the page hides it from screen readers) and it is not in the
page's Markdown. The post need not show it as an `<image>` block; it is
uploaded with the post's other images all the same. A wide image of at
least 2400 × 1500 pixels, calm where the post's column sits, fills a
large screen; keep it under the upload limit of 5 MB (a JPEG or a WebP
of about 300 KB loads without holding up the post).

### `<hero>`

| Child | From | Limits |
|---|---|---|
| `<headline>` | front matter `title` again | the type `heading`: not empty, no `.` at the end, any number of words; inline `<em>` and `<code>` only |
| `<lede>` | the body's first paragraph, before the first `##` | inline text (below), no sentence limits; required. Anything else before the first `##` (a second paragraph, code, an image, a list) is refused. |
| `<author>` | the writer, below | |
| `<published>` | the day of the first publish | `xs:date`, `YYYY-MM-DD`; kept when the post is published again |

A post's headline is its title, so a title ending in a period is
refused by the schema. News has no word limit on it: the other kinds'
1 to 8 words are for generated copy, and people write news.

### `<author>`

```xml
<author src="../images/LOGIN.jpg" href="https://github.com/LOGIN">Dario Hamidi</author>
```

- The text is the writer's GitHub name, or the login when the profile
  has none: plain text, one line.
- `href` is `https://github.com/LOGIN` (any https URL validates).
- `src` is the portrait, `../images/LOGIN.EXT`, where `LOGIN` is the
  GitHub login **in lowercase** (the schema allows `[a-z0-9-]+` and
  `jpg`, `png` or `webp`: `^\.\./images/[a-z0-9-]+\.(jpg|png|webp)$`).
  The converter looks for `content/images/LOGIN.jpg`, then `.png`, then
  `.webp`, and names the first it finds.
- **When none exists**, the converter fetches
  `https://github.com/LOGIN.png?size=96` and writes it as
  `content/images/LOGIN.png`, in the same commit as the post. Nothing in
  the schema or the build checks that the file exists: without it the
  page shows a broken image and `mise run test` fails with
  `news/NAME/index.html: /assets/images/LOGIN.png: no such file in the
  build`. If the fetch fails, the publish fails with that problem; it
  never writes a post whose portrait is missing.

The image is shown at 48 × 48 pixels, round, beside the name and the
date; its `alt` is empty, since the name is beside it.

### `<section>`

Each `##` heading starts a section, which runs to the next `##`.

| | |
|---|---|
| `id` | the heading's slug (below), an `xs:ID`, unique in the page; the section's anchor (`/news/NAME/#id`). Once the post is published, a section keeps its id when its heading changes (the converter keeps the ids of the published revision, matched by position, or a front matter map; ADR 0023). |
| `<heading>` | the heading's text: the type `heading`, not empty, no `.` at the end, any number of words, inline `<em>` and `<code>` only (no link, no `<strong>`) |
| blocks | at least one, in the order of the Markdown |

The slug: the heading's text without markup, lowercased; every run of
characters other than `a-z` and `0-9` becomes one `-`; leading and
trailing `-` removed; prefixed with `s-` when it starts with a digit;
`-2`, `-3`, … appended to repeat one already used in the page. An empty
slug is refused.

No other attributes: a post's section has no `kind`, `answers` or
`layout`.

### Blocks

| Markdown | XML |
|---|---|
| a paragraph | `<passage>` |
| a fenced code block | `<code language="…"><![CDATA[…]]></code>` |
| an image alone in its paragraph | `<image src alt>`, with `<caption>` from its title |
| a list (`-`, `*`, `1.`) | `<list>` of `<item><text>` (`ordered="true"` for `1.`) |

**Paragraphs.** Every paragraph of a post is a `<passage>`, the
element of prose read at length. On a news page it has no limits: any
number of sentences, of any length (on the other kinds of page the
schema holds a passage to five sentences of at most 32 words, and a
`<p>` to three of at most 30). A passage must not be empty. Line breaks
inside a Markdown paragraph are spaces.

**Code.** `language` is one of the schema's: `xml`, `scxml`,
`javascript`, `typescript`, `python`, `c`, `shell`, `yaml`, `toml`,
`json`, `jsonl`, `markdown`, `text`. The fence's info string maps:
`js`, `mjs`, `javascript` → `javascript`; `ts`, `typescript` →
`typescript`; `py`, `python` → `python`; `sh`, `bash`, `shell`,
`console`, `zsh` → `shell`; `yml`, `yaml` → `yaml`; `xml`, `scxml`,
`c`, `toml`, `json`, `jsonl`, `markdown` (`md`) as named; none, or
`text`, `txt`, `plain` → `text`. Any other language is refused. The
code goes in a CDATA section as written (a `]]>` inside it is split as
`]]]]><![CDATA[>`); the build removes the common indentation and the
blank first and last lines. Every block but `text` is highlighted and
has a copy button. A post's code is shown, not run; `src`, `file`,
`lines` and `role` are not used.

**Images.** `![ALT](IMAGE.png "CAPTION")`, alone in its paragraph:

```xml
<image src="../images/news/NAME/IMAGE.png" alt="ALT">
  <caption>CAPTION</caption>
</image>
```

- `src` is always `../images/news/NAME/IMAGE.EXT`, the post's own
  directory (the schema refuses another directory, another extension,
  and an image on a page that is not a post). The Markdown names the
  image by its file name; the converter writes the bytes there.
- `alt` is required and not empty: an image without alt text is
  refused. One line, plain text.
- `<caption>` is optional, inline text (below); shown under the image.
- An image inside a paragraph's text is refused.

**Drawings.** `![ALT](IMAGE.svg)`, alone in its paragraph, is a drawing,
written into the page rather than linked, so it takes the site's colors
in the light and the dark theme and its fonts:

```xml
<figure src="../images/news/NAME/IMAGE.svg">
  <description>ALT</description>
</figure>
```

- The alt text is the drawing's description, shown under it and its
  accessible name, so a drawing has no caption of its own.
- The drawing holds only shapes, text, patterns and markers (`svg`, `g`,
  `defs`, `title`, `desc`, `pattern`, `marker`, `clipPath`, `path`,
  `rect`, `circle`, `ellipse`, `line`, `polyline`, `polygon`, `text`,
  `tspan`) and their geometry and text attributes: no script, link,
  image or `foreignObject`. Its colors and font families are the
  page's `figure__*` classes (`figure__ink`, `figure__accent-chip`,
  `figure__mono`, ... in `style/site.css`); `fill` and `stroke` may say
  only `none` or `url(#id)`. The support server refuses any other at its
  upload, and the build stops on it, naming the file.
- It may move: `animate` changes `opacity`, `fill-opacity`,
  `stroke-opacity`, `stroke-dashoffset` or `stroke-dasharray`, and
  `animateMotion` moves an element along a `path` (with `values`,
  `keyTimes`, `keyPoints`, `keySplines`, `calcMode`, `dur`,
  `repeatCount`, `rotate`, and `fill` as `freeze` or `remove`). The page
  plays it while it is on screen; with reduced motion it stands still at
  90 % of its longest `dur`, so draw that frame as the still picture.
- One `<style>` right under `<svg>`, of plain rules for the `figure__*`
  classes (no `@import`, no escapes, no `url()` but `url(#id)`), colours
  the drawing where the page's classes are missing: in Obsidian and in a
  file viewer, a `prefers-color-scheme: dark` block for the dark theme.
  The page drops it.
- Its ids may repeat another drawing's: the page prefixes each
  drawing's ids and the references to them.
- At most 512 KB. A share or mood image is a picture, never a drawing.

**Lists.** One `<item><text>…</text></item>` per item, its text inline
(below). No nested lists, no paragraphs or code inside an item.

### Inline text

In `<lede>`, `<passage>`, `<p>`, `<caption>` and a list's `<text>`:

| Markdown | XML |
|---|---|
| `*word*`, `_word_` | `<em>word</em>` |
| `**word**`, `__word__` | `<strong>word</strong>` |
| `` `code` `` | `<code>code</code>` |
| `[text](https://…)` | `<link href="https://…">text</link>` |
| `[text](https://tinyactors.dev/PATH#ANCHOR)` | `<link to="PAGE-ID" section="ANCHOR">text</link>` when `PATH` is a page of `content/` (its `<page path>`, whose `id` it names), else `href` |

- Inside `<em>`: text only. Inside `<strong>`: text, `<em>`, `<code>`.
  Inside `<link>`: text, `<em>`, `<code>`. Inside `<code>`: text.
- A link's `href` is `https://` (the schema refuses `http:` and
  relative links). A `to` link is checked by the build: one to a page
  or section the site lacks stops it, so link the site only by pages
  the checkout has.
- In a `<headline>` or `<heading>`: `<em>` and `<code>` only.

### What is refused

Everything the table above does not name, each reported with its line
before anything is written: headings other than `##` after the body
starts (`#`, `###` and deeper), HTML, block quotes, tables, footnotes,
horizontal rules, nested lists, hard line breaks, images that are not
alone in their paragraph, links that are not https, reference-style
links, a section with no block. The site's other blocks (`problem`,
`claims`, `example`, `table`, `figure`, `actions`, …) are not made from
Markdown.

## What the schema and the build check

| Check | Where | Message, roughly |
|---|---|---|
| a post is of kind `news`, and only a post is | schema, `page` | `(: a post is news`, `(: only a post is news` |
| headline, heading: not empty, no final period (no word limit in news) | schema, type `heading` | `normalize-space(.) != ''`, `(: no period at the end :)` |
| a passage only on an explanation, tutorial or news page (no length limits in news) | schema, `page` | `(: a passage is the explanation, the tutorial or the news voice` |
| the words "formal verification" anywhere | schema, `page` | `(: never 'formal verification'` |
| description: ends a sentence, at most 200 characters | schema, `sentence` | `cvc-pattern-valid`, `cvc-maxLength-valid` |
| a date is `YYYY-MM-DD`; a post has an author | schema, `published`, `hero` | `cvc-datatype-valid`, `(: a post names who wrote it :)` |
| portrait under `content/images/` | schema, `author` | `(: a portrait from content/images :)` |
| images from `content/images/news/NAME/`, only in a post | schema, `page` | `(: an image is a post's` |
| the share image is one of the post's images, or says what it shows | schema, `page` | `(: a post's share image is one of the images it shows, or says what it shows` |
| the mood image is from `content/images/news/NAME/`, only on a post | schema, `page` | `(: a mood image is a post's` |
| links are https or name a page of the site | schema, `link`; build | `cvc-pattern-valid`; `a link to the page "x", which the site does not list` |
| a post is served under `/news/` | build | `a post served at /x/, outside the news's path /news/` |
| every image and portrait exists | `mise run test` | `…: no such file in the build` |
| `/news/NAME/` in `published-urls.txt` | `mise run test` | `published-urls.txt: lacks /news/NAME/` |

Run the schema alone with `mise x -- sxml validate
--schema=website/schema/site.xsd website/content/news/NAME.xml`; the
build (`mise run build` in `website/`) is the last check (ADR 0023).
The site's rule that a claim needs its source is a `<claim>`'s
(`<source>` is required); a post made from Markdown has no claims, so
link the source of a number in the sentence that gives it.

## The example's Markdown

`kit/test/news/hibernating-carts.xml` is this note, written by
`dhamidi`, first published on 2026-12-04. Its last section's first
paragraph is one sentence of 68 words, which no other kind of page
allows:

````markdown
---
title: Shopping carts that sleep between clicks
description: "A shop keeps a cart actor per visitor and hibernates the idle ones into SQLite: what that costs, and what we would change."
share_image: memory-by-population.png
mood_image: carts-at-rest.jpg
---

Most carts in a shop sit idle while their visitor reads a product page. We kept one actor per cart and let the idle ones *hibernate*, to see what it costs.

## One actor per cart

Each cart is an actor of one chart, `cart.scxml`, with three states: `browsing`, `checkout` and `paid`. The host keeps at most a thousand carts in memory.

Past that bound, the host writes the carts that have not run lately to the store and frees them. A cart comes back on its next event, **with the state it reached**.

```js
const host = new Host(compiled, {
  system: "shop",
  store: new SQLiteStore("carts.db"),
  resident: 1000,
});
host.spawn("cart", { name: "cart-42" });
```

![The cart chart: browsing, checkout and paid, with the events between them.](cart-states.png)

## What it costs in memory

A hibernated cart holds no memory in the process: its blob is a row in SQLite. The [hibernation guide](https://tinyactors.dev/guides/hibernation/#a-store-and-a-bound) shows the store and the bound.

![Resident memory of the shop at 10,000 to 2,000,000 carts, with a thousand in memory.](memory-by-population.png "Resident memory by population, measured with `examples/memory`.")

- A resident cart costs what its chart holds.
- A hibernated cart costs one row in the store.

## What we would *change*

We would load a cart before its visitor clicks, from the page view that precedes the click, because most visitors who open a product page come back to their cart within a minute or two, and a cart that is already in memory when they do answers their first click without a read from the store, which is the one wait a visitor of the shop could notice. The [decision record](https://github.com/tinyactors-dev/tinyactors/blob/main/docs/adr/0023-news-published-from-obsidian.md) says how this post was published.

1. Watch the page views.
2. Wake the cart with `host.wake`.
````
