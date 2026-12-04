# A site kit: tinyactors.dev's machinery, released, for every project's site

**Status:** Sketch (2026-12-04). An outline from a discussion with the
maintainer; nothing here is decided or scheduled.
**Touches:** website (its machinery extracted into a released kit, its
content the kit's first user), a new site for tinyscript, later the
sites of staticjs, scxmljs (tinyactors-dev/scxmljs) and sxml
(tinyactors-dev/sxml), the copywriter (its work packet), tinyactors-support
(its Markdown converter).
**Not a plan:** ADRs and roadmaps win.

## The question

The projects of tinyactors-dev each have a site under tinyactors.dev,
each built differently. The maintainer asked how project sites should be
made, starting with tinyscript's, and how the machinery that keeps
tinyactors.dev's copy honest (audiences and their needs, voices with
checked limits, claims with sources, cold reads, the copywriter's
convention) can serve every site, including those of scxmljs and sxml,
which live in repositories of their own.

## Whom it serves, what exists, who pays, what is out

**First, the maintainer and the agents who write copy**: one way to make
a site, whose checks refuse generic copy (headings, sentence and
paragraph limits, claims without a source, eyebrows), whose needs report
shows what no page answers yet, and which the copywriter reviews on any
page. **Then each project's readers**, who get sites that say what the
project does, prove it, and keep their URLs. **Then agents reading the
sites**: `llms.txt` and a Markdown twin of every page everywhere.

**What exists:**

| | tinyactors.dev | staticjs | scxmljs | sxml |
|---|---|---|---|---|
| Repository | monorepo `website/` | monorepo `staticjs/site/` | its own | its own |
| Stack | XML content, XSD 1.1, XSLT run by sxml | VitePress | a Bun build (`site/src/*.ts`) | VitePress, build scripts, XQuery |
| Prose | XML | Markdown | Markdown (`docs/*.md`) | Markdown, much of it in an XML catalog (`documentation/guides.xml`) |
| Reference | the CLI from its help, API maps | links to the header | TypeDoc | 1,055 reference pages (functions, XPath, XSLT, XSD) |
| Interactive | live examples, the anthill, the lab | live samples, the pipeline explorer | the playground, the explorer, two demo applications (llm-chat, pi-durable) | playgrounds (Estonia, Kubernetes, migration) |
| Else | audiences, voices, the needs report, cold reads, `published-urls.txt` | `llms.txt`, Markdown per page | a deterministic media pipeline, search, conformance tables | a book of 25 chapters with listings, glossary popovers |
| Hosting | a Cloudflare Worker | a Cloudflare Worker | GitHub Pages | GitHub Pages |

They share the design system's tokens and `llms.txt`. Only
tinyactors.dev has the checks. The convention a page publishes
(`<meta name="page-kind">`, `<link rel="audience">`, the voice files,
`llms.txt`) is already written so that any site can adopt it, and the
copywriter reads only that.

**Who pays:** the website's maintainers, once, to extract the kit and
release it; each project, to migrate, which means converting its prose,
rewriting what fails the limits and keeping its URLs. The kit adds
nothing to any library's release.

**Out of scope:** moving scxmljs or sxml into the monorepo; changing a
project's host as part of a migration; the interactive applications
themselves (each project builds its own); a search service.

## 1. A released kit, not a directory

scxmljs and sxml have their own repositories, CI and deploys, so a
directory per site inside the monorepo cannot hold their content without
tying their releases to ours. The kit is a versioned tool, as sxml
already is for the website (`website/mise.toml` pins it):

- the schema (`site.xsd`, `audience.xsd`, `voice.xsd`);
- the stylesheets (`site.xsl`, `markdown.xsl`, `needs.xq`);
- the layout over the design system, and the components;
- the tasks: validate, build, check links and anchors, check published
  URLs, the needs report, cold reads.

Each site pins a release and keeps its content in its own repository.
The kit's source stays in `website/` and is released like the other
components; tinyactors.dev is its first user.

## 2. What the kit needs, from the other sites

1. **Markdown in, the schema's XML out.** scxmljs and sxml write
   Markdown, and tinyactors-support already converts Markdown to the
   site's XML for news (`website/docs/news-markdown.md`). Generalized, a
   guide stays Markdown in its repository, the kit converts it, and the
   schema checks the result, so a writer gets every check without
   writing XML.
2. **Words the site did not write keep the structure checks, not the
   limits.** sxml's reference pages describe functions from W3C
   specifications; TypeDoc writes scxmljs's API pages. As with news, a
   page marked generated or quoted is exempt from the limits on words
   and sentences.
3. **A page that is an application.** The demos and playgrounds are
   applications with their own builds. The kit frames them: a page with
   its purpose, audiences and lede, whose body mounts a bundle the
   project built (an `<app src>` block), as `<ta-playground>` does for
   the anthill.
4. **Series.** sxml's book is chapters in order with their listings
   (site-anatomy's page type "series"): order, previous and next, and
   listings from files.
5. **Generated tables, transcluded:** conformance, measurements,
   coverage, each kept in the one file a program writes.
6. **A glossary:** a `<term>` element and a site's glossary, shown as a
   popover, as sxml does.
7. **Search:** a static index the kit builds, vendored, for sites of a
   thousand pages and more.
8. **Code that ran, run by each project.** A `<code src>` beside its
   `role="output"` is checked for its output file; the project's own
   tests write that file. Across repositories, that is the contract
   that holds.
9. **Static output first.** GitHub Pages serves files only: no
   `_redirects` and no negotiation of Markdown by `Accept`. The kit
   writes static files with each page's `.md` beside it and `llms.txt`;
   a Worker is optional.
10. **Voices in two layers.** A shared base voice holds the rules that
    hold for any developer site (headings, rhythm, numbers, negatives,
    no hype); each site's voices extend it across files and add their
    terms and product name.
11. **The copywriter knows which content it reviews.** Its work packet
    names `website/content/site.xml` today
    (`copywriter/src/core/packet.mjs:103`); it names the reviewed site's
    content instead, and each origin gets its switch for the widget.

## 3. Migration

- **Published URLs first.** A migration starts by recording the site's
  current sitemap as its `published-urls.txt`. On GitHub Pages, a moved
  page becomes a stub with a `refresh` meta and a canonical link; on a
  Worker, a line of `_redirects`.
- **Limits report before they refuse.** Converted copy will fail the
  limits in many places, so a migrating site runs the checks as a
  report, page by page, until each page is rewritten; the needs report
  works the same way.
- **The kit vendors no project's engine.** CodeMirror, QuickJS and
  sxml's WebAssembly stay with the applications that use them.
- **Highlighting** must cover XQuery, XSLT and XPath for sxml's pages
  (unverified: whether highlight.js's grammars are good enough).

## 4. The order, each step with its gate

1. **Extract the kit**, tinyactors.dev its only user. Gate: `build/site`
   is the same bytes before and after.
2. **tinyscript, a new site on the kit** (`tinyscript.tinyactors.dev`),
   with no URLs to keep and no Markdown to convert. Gate: a second site
   built, tested and deployed from one release of the kit.
3. **staticjs**: small, in the monorepo, on a Worker already; the first
   Markdown converted and the first URLs kept. Gate: every published
   URL answers, every page passes the checks.
4. **scxmljs**: Markdown guides, TypeDoc, the demo applications, its
   media pipeline kept. Gate: as staticjs's.
5. **sxml**, the largest: the reference pages, the book, the
   playgrounds, the glossary. Gate: as staticjs's.

## 5. Decisions to take

1. The kit's form: a released tool each site pins (recommended), or
   content in the monorepo for monorepo projects only.
2. Markdown as an input for guides, converted and checked (recommended),
   or XML only.
3. The kit's home: `website/`, released like the other components
   (recommended), or a repository of its own.
4. Hosting after a migration: each project keeps its host
   (recommended), or every site moves to a Worker.
5. The tinyscript site's content before tinyscript's first release:
   the pages that need no binary (the pitch, explanations, status,
   coverage), its examples waiting for a release to pin.
