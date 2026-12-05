# The site kit

What builds every site under tinyactors.dev from its content: the content
model, the stylesheets that turn it into pages and the site for agents,
the components the pages load, the build, and the checks. tinyactors.dev
(`website/`) is its first site.

A site is a directory with `content/site.xml` and the pages it lists,
`style/site.css` (its layout over the design system), and a `mise/` whose
tasks build it with `Kit::Site.new(dir).build!` into `build/site`.

| Path | What it is |
|---|---|
| `schema/site.xsd` | what content may say, as XSD 1.1: every element is documented there, including `<build>` |
| `schema/audience.xsd`, `schema/voice.xsd` | the published formats of audience and voice files |
| `render/site.xsl` | content to HTML, `sitemap.xml`, feeds, the namespaces' pages, the audience and voice files |
| `render/markdown.xsl` | each page as Markdown, `llms.txt`, `llms-full.txt` |
| `render/needs.xq` | the needs report, `build/needs.json` |
| `design/tokens.xml` | the design tokens, as data: every token of the tinyactors design system, by theme |
| `style/*.css` | the kit's styles, one file per part of a page (layout, hero, sections, code, ...) |
| `components/` | the custom elements and scripts the pages load, served at `/assets/components/` |
| `icons/platforms/` | the platforms' icons a package's `runs-on` shows |
| `lib/kit.rb` | the build: validate, transform, redirects, assets, vendored packages, live examples, the copywriter |
| `tools/serve.mjs` | serves a build as Cloudflare does; `tools/range.mjs` answers byte ranges |
| `tools/copy-read.mjs` | a cold read of a page's copy by Gemini |
| `test/` | documents the schema must refuse (`invalid/`), sites the build must refuse (`broken-*/`), the example post |

## Styles and tokens

A site's one stylesheet, `/assets/site.css`, is in this order: the design
system's fonts; the design tokens of `design/tokens.xml` as CSS custom
properties (`:root` for the light theme, `[data-theme="dark"]` for the
dark one); the site's own tokens from `site.xml`; the design system's
element defaults and components; the kit's `style/*.css` in the order
`Kit::STYLES` names; then the site's `style/site.css`.

The kit's styles style what the kit's stylesheet writes and nothing a
site adds: each part of a page has its file, and uses only tokens. A site
styles its own elements in its own `style/site.css`.

The tokens are the tinyactors design system's
(`.agents/skills/tinyactors-design/tokens/`), so a site that sets none
looks like tinyactors.dev; the website's test fails when the two
disagree. A site changes its look with tokens, not rules:

```xml
<build>
  <design>
    <token name="accent" value="#7A3E9D"/>
    <token name="accent" value="#B98BD3" theme="dark"/>
  </design>
</build>
```

## What a site sets

Everything about the build that differs between sites is data in
`site.xml`, never code in the kit:

- `origin` and `alias` on `<site>`;
- `<build>`: the brand files (`<brand>`), the npm packages the pages load
  and the import map naming them (`<vendor>`), the addresses that moved
  (`<redirects>`), the design tokens it changes (`<design>`), and
  whether the copywriter's widget loads (`<copywriter/>`).

## What a site adds

A site with more than the kit extends it in three places, each named:

- **Its schema** (`schema/site.xsd`) overrides the kit's group
  `site-extension` (`xs:override`) with its own elements at the end of
  `site.xml`.
- **Its stylesheet** (`render/site.xsl`) imports the kit's and overrides
  its hooks: the modes `head-before-styles`, `head-after-styles` and
  `body-end` on a page, `f:hero-exhibit` with the mode `hero-exhibit`, and
  `f:url`.
- **Its build** subclasses `Kit::Site` and fills in its hooks
  (`transform_params`, `after_transform`, `extra_redirects`,
  `version_inputs`, `extra_assets`, `after_live`, `extra_headers`).

`website/mise/website.rb` does all three for tinyactors.dev's CLI
section, API references, home page motion and presence ants.
