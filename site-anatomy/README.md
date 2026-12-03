# site-anatomy

The structure of developer tools' websites, as data: a vocabulary that
describes any site in terms none of them uses for itself, what three
sites showed in those terms, and the structure they agree on. It exists
so a site (ours included) can be compared with them slot by slot,
without borrowing one site's words, and so the structure can be linked
to the answers of the interviews in `../interviews/`.

Read 2026-11-29: rivet.dev, stately.ai, effect.website.

## The model

Four levels, each built from the one below:

- an **area** is a part of the site with one job for the visitor
  (Evaluation, Learning);
- a **page type** is a kind of page with its moves in order (Front door,
  Head-to-head, Price list);
- a **move** is what one section does for the reader (Promise, Pain,
  First step); each has a `test` that decides whether a section makes
  it, and a family, the reader's question it answers (Orient, Persuade,
  Explain, Commit, Resolve, Navigate);
- a **form** is the visible shape that carries a move (Number strip,
  Before/after pair, Live widget).

## The files

| File | What it holds |
|---|---|
| `vocabulary.xml` | the levels, families, moves, forms, areas and page types |
| `sites/<site>.xml` | one site as read: its navigation, each page read section by section (heading, moves with one main, forms, a note quoting what decided them), the page types seen but not read (`has`), its footer |
| `ideal.xml` | the front door's slots in order, the rules all three sites follow, and the site map; each slot and page type with its status |
| `schema/anatomy.xsd` | the schema of all of them (XSD 1.1), with each element's meaning |
| `lib.xsl`, `check.xsl`, `report.xsl` | what `mise run check` and `mise run report` run |

A status is not an opinion: a slot or page type is **required** when all
the sites read have it, **recommended** when all but one do, **optional**
otherwise. A slot's `fill` says what counts: which moves, matched any or
all, and where on the front door (anywhere, the opening screen, the
section right after it, or the footer). `mise run check` recomputes every
status from the sites and fails when `ideal.xml` disagrees, so adding a
site, or reading one again, shows at once which statuses move.

## Linking an answer from an interview

Any move, page type, section, slot, rule or site-map entry can carry
`<answer>` elements pointing into an interview:

```xml
<answer interview="homepage-positioning" ref="unaccounted-billing-time" status="proposed">
  The pain the maintainer lived: a 20-minute interval nobody had seen.
</answer>
<answer interview="homepage-positioning" select="adoption/step[@order = '2']" status="confirmed">
  The adoption path starts with an agent extracting the statecharts.
</answer>
```

`interview` is the interview's id (its root's `@id`); `ref` an element's
`@id` inside it; `select` an XPath 4.0 expression evaluated from that
element, or from the interview's root without `ref`. The check fails on
an answer that selects nothing. `status` is "proposed" for a writer's
reading and "confirmed" once the maintainer agrees. The links in
`ideal.xml` today are all proposed.

## Homepage link audit

[Homepage links](audits/homepage-links.xml) records the public landing page
as read on 3 December 2026. A page groups its exact destinations, including
fragments. Incoming links retain their labels and placements. A link can
have its own verdict when it makes a different promise from another link
to the same destination.

A direct destination answers the claim, a partial destination leaves
some of it unsupported, and a mismatch answers a different question.
Navigation links are reviewed for orientation. Unverified links could
not be read in the audit browser. Evidence describes what a reader can
observe. Each proposed change has a stable finding ID, priority, file
and XPath relative to that file.

```sh
mise exec -- sxml validate --schema=schema/homepage-links.xsd audits/homepage-links.xml
mise exec -- sxml xquery --context-item=audits/homepage-links.xml --expression='//finding[@priority = "high"]'
```

## Tasks

```sh
mise run check     # validate against the schema, then every reference, answer and status
mise run report    # the slots, each front door's moves, the site map and the answers, as Markdown
```

Both run sxml (pinned in `mise.toml`) from the repository's root, where
the interviews are. Anything else is a query away, for example the main
move of every section of Stately's front door:

```sh
sxml xpath --context-item=site-anatomy/sites/stately.xml \
  'string-join(//page[@type = "front-door"]/section/move[@main = "true"]/@ref, " ")'
```

## Adding a site

Copy a file of `sites/`, read the site's front door section by section,
give each section one main move by the move's `test`, and set `basis` to
"read" or "headings" for how closely you read it. Add a page type the
site has but you did not read as `has`. Then `mise run check`: it names
each status in `ideal.xml` the new site changes.
