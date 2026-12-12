# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'json'
require 'net/http'
require 'open3'
require 'pathname'
require 'toolchain'

# The site kit (website/kit/, kit/README.md): what builds a site from its
# content. A site is a directory with content/site.xml and the pages it
# lists; Kit::Site builds it into build/site. A site with more than the kit
# subclasses Kit::Site and fills in its hooks (tinyactors.dev's
# mise/website.rb), and gives its own schema and stylesheet, which extend
# the kit's.
module Kit
  ROOT = Pathname.new(__dir__).join('..').expand_path
  REPO = ROOT.parent.parent
  # The design system, one copy for the repository: its tokens and
  # components are put ahead of a site's own styles, its fonts and brand
  # files copied, so a site follows it without a copy of its own in git.
  DESIGN = REPO.join('.agents/skills/tinyactors-design')
  # wrangler, which deploys a site to Cloudflare.
  WRANGLER = 'wrangler@4.146.0'
  # The design tokens, as data (kit/design/tokens.xml): every token of the
  # design system by theme, which the build writes as CSS custom properties.
  TOKENS = ROOT.join('design/tokens.xml')
  # The design system's stylesheets that are not tokens, in its order
  # (styles.css): the fonts first, the element defaults and its components
  # after the tokens.
  DESIGN_FONTS = 'tokens/fonts.css'
  DESIGN_STYLES = %w[tokens/base.css components/components.css].freeze
  # The kit's own styles (kit/style/), one file per part of a page, in the
  # order they cascade: the responsive rules after the layout they adapt.
  STYLES = %w[layout search hero sections code playground live bars memory board docs responsive news outputs api pitch protocol-log].freeze
  # The schema of a site's data/*.xml, by the namespace of its root: what
  # a page's <progress>, <comparison>, <layout>, <board>, and <fact> draw from.
  DATA_SCHEMAS = { 'https://www.tinyactors.dev/ns/bars' => 'bars.xsd', 'https://www.tinyactors.dev/ns/layout' => 'layout.xsd',
                   'https://www.tinyactors.dev/ns/board' => 'board.xsd', 'https://www.tinyactors.dev/ns/facts' => 'facts.xsd' }.freeze
  # The copywriter (copywriter/, an application of its own).
  COPYWRITER = REPO.join('copywriter')

  # What the kit reads of site.xml's <build> and the site's attributes, as
  # JSON (sxml xquery): one read per build.
  CONFIG_QUERY = <<~XQUERY
    declare namespace s = "https://www.tinyactors.dev/ns/site";
    let $site := /s:site
    return map {
      'name': string($site/s:name),
      'origin': string($site/@origin),
      'alias': string($site/@alias),
      'brand': array { $site/s:build/s:brand/s:file ! map { 'name': string(@name), 'src': string(@src), 'from': string((@from, 'design')[1]) } },
      'vendor': array { $site/s:build/s:vendor/s:package ! map {
        'id': string(@id), 'name': string(@name), 'from': string(@from), 'files': array { tokenize(@files) } } },
      'moved': array { $site/s:build/s:redirects/s:moved ! array { string(@from), string(@to) } },
      'copywriter': exists($site/s:build/s:copywriter),
      'design': array { $site/s:build/s:design/s:token ! map { 'name': string(@name), 'value': string(@value), 'theme': string((@theme, 'light')[1]) } },
      'source': string(($site/s:packages/@source, $site/@source)[1]),
      'changelogs': array { distinct-values($site/s:packages/s:package/@changelog ! string()) }
    }
  XQUERY

  # A query file of the kit run on `context`, its JSON result parsed, or
  # the failure's message. It runs in the query's directory: sxml 0.5.0
  # resolves an `import schema ... at` against the working directory, not
  # the query's location.
  def self.xquery(query, context)
    out, status = Open3.capture2e('sxml', 'xquery', "--context-item=#{Pathname.new(context).expand_path}", '--method=json',
                                  query.basename.to_s, chdir: query.dirname.to_s)
    status.success? ? [JSON.parse(out), nil] : [nil, out]
  end

  # The tokens of kit/design/tokens.xml, validated against their schema
  # (kit/render/tokens.xq): [{name, value, theme}], in order.
  def self.tokens
    @tokens ||= begin
      tokens, error = xquery(ROOT.join('render/tokens.xq'), TOKENS)
      abort "kit: reading #{TOKENS} failed:\n#{error}" if error
      tokens
    end
  end

  # Tokens as CSS: one :root block for the light theme, one
  # [data-theme="dark"] block for the dark theme's.
  def self.tokens_css(tokens)
    { 'light' => ':root', 'dark' => '[data-theme="dark"]' }.filter_map do |theme, selector|
      chosen = tokens.select { |token| token['theme'] == theme }
      "#{selector}{\n#{chosen.map { |token| "--#{token['name']}:#{token['value']};" }.join("\n")}\n}\n" unless chosen.empty?
    end.join
  end

  class Site
    attr_reader :root, :content, :build, :out, :examples, :schema, :stylesheet

    def initialize(root)
      @root = Pathname.new(root).expand_path
      @content = @root.join('content')
      @build = @root.join('build')
      @out = @build.join('site')
      @examples = @root.join('examples')
      # A site's own schema and stylesheet extend the kit's; a site with
      # nothing of its own uses the kit's.
      @schema = [@root.join('schema/site.xsd'), ROOT.join('schema/site.xsd')].find(&:file?)
      @stylesheet = [@root.join('render/site.xsl'), ROOT.join('render/site.xsl')].find(&:file?)
    end

    # The site's name in messages: its directory's.
    def label = root.basename.to_s

    def fail!(message)
      abort "#{label}: #{message}"
    end

    # Runs `command`, streaming its output; fails the task when it fails.
    def run(*command, chdir: root, env: {})
      puts "$ #{command.join(' ')}"
      system(env, *command.map(&:to_s), chdir: chdir.to_s) or fail!("#{command.first} failed")
    end

    # `command`'s output and whether it succeeded, without failing.
    def capture(*command, chdir: root)
      out, status = Open3.capture2e(*command.map(&:to_s), chdir: chdir.to_s)
      [out, status.success?]
    end

    # The body at `url`, following the redirects of a release asset.
    def download(url, redirects = 5)
      response = Net::HTTP.get_response(URI(url))
      return response.body if response.is_a?(Net::HTTPSuccess)
      return download(response['location'], redirects - 1) if response.is_a?(Net::HTTPRedirection) && redirects.positive?

      fail!("#{url}: #{response.code}")
    end

    def site_xml = content.join('site.xml')

    # site.xml's <build> and the site's attributes (CONFIG_QUERY).
    def config
      @config ||= begin
        out, ok = capture('sxml', 'xquery', "--context-item=#{site_xml}", '--method=json', "--expression=#{CONFIG_QUERY}")
        fail!("reading site.xml failed:\n#{out}") unless ok
        JSON.parse(out)
      end
    end

    def origin = config['origin']
    # The other origin, which redirects to `origin` (site.xml's alias).
    def alias_origin = config['alias']

    # The content's documents: the site, then its pages, its guides and its
    # posts (site.xml's <posts src="news/">).
    def documents = [site_xml, *content.glob('pages/*.xml').sort, *content.glob('guides/*.xml').sort, *content.glob('news/*.xml').sort]

    # Every source document of the site, by the schema it is valid
    # against: the content against the site's schema, the design tokens
    # against theirs. A subclass adds its own. The documents the build
    # makes (the dates, the captures) are validated by the stylesheet as it
    # reads them (kit/schema/build.xsd).
    def sources
      data = root.glob('data/*.xml').sort.group_by do |file|
        namespace = file.read[/<[\w:]+\s[^>]*?xmlns="([^"]+)"/, 1]
        DATA_SCHEMAS.fetch(namespace) { fail!("#{file.relative_path_from(root)}: no kit schema for its namespace #{namespace.inspect}") }
      end
      { schema => documents, ROOT.join('schema/tokens.xsd') => [TOKENS] }.merge(data.transform_keys { |name| ROOT.join('schema', name) })
    end

    # Validates every source document against its schema (mise run
    # validate, which build and test depend on), then checks that every
    # <fact ref="..."/> resolves against site.xml's <facts src="..."/>.
    def validate!
      sources.each do |against, files|
        run('sxml', 'validate', "--schema=#{against}", *files)
        puts "#{label}: #{files.size} documents valid against #{against.relative_path_from(root)}"
      end
      validate_facts!
    end

    def validate_facts!
      report, error = Kit.xquery(ROOT.join('render/facts.xq'), site_xml)
      fail!("kit/render/facts.xq failed:\n#{error}") if error
      return if report['unresolved'].empty?

      lines = report['unresolved'].map { |item| "  #{item['file']}: #{item['reason']} \"#{item['ref']}\"" }
      fail!("unresolved <fact> references:\n#{lines.join("\n")}")
    end

    def page_id(file) = file.read[/<page\b[^>]*\bid="([^"]+)"/, 1]

    # Where the build writes a page's Markdown: "/" as index.md, "/x/" as
    # x/index.md, "/x" as x.md.
    def markdown_of(file)
      path = file.read[/<page\b[^>]*\bpath="([^"]+)"/, 1]
      path.end_with?('/') ? out.join(path.delete_prefix('/'), 'index.md') : out.join("#{path.delete_prefix('/')}.md")
    end

    # The readers a page is written for, as site.xml describes them: what a
    # cold reader must judge the page's terms against.
    def audiences_of(file)
      ids = file.read[/<purpose\b[^>]*\bfor="([^"]+)"/, 1].to_s.split
      site = site_xml.read
      ids.map do |id|
        block = site[%r{<audience id="#{Regexp.escape(id)}">(.*?)</audience>}m, 1].to_s
        field = ->(name) { block[%r{<#{name}>(.*?)</#{name}>}m, 1].to_s.gsub(/<[^>]*>/, '').split.join(' ') }
        "- #{field.call('name')}: #{field.call('description')} Knows: #{field.call('knows')}"
      end.join("\n")
    end

    # ----------------------------------------------------- cold reads

    # The cold reads of the pages' copy (mise run copy:read): one line a
    # read, "<content file> <hash of its words> <date> <model> <result>",
    # the result "clean", "accepted <n>: <the writer's reason>" or
    # "baseline" (a page whose words were there before reads were
    # recorded). The last line of a file counts.
    def copy_reads_file = root.join('copy-reads.txt')

    # The pages a reader reads: every page's document but site.xml (the
    # navigation and the voices, whose words no single page carries).
    def copy_documents = documents - [site_xml]

    # The hash of a page's words: its text without markup or attributes, so
    # moving a code block's lines or a link's target needs no new read, and
    # changing a sentence does.
    def copy_hash(file)
      text = file.read.gsub(/<!--.*?-->/m, ' ').gsub(/<[^>]*>/, ' ').split.join(' ')
      Digest::SHA256.hexdigest(text)[0, 16]
    end

    def copy_reads
      return {} unless copy_reads_file.file?

      copy_reads_file.readlines(chomp: true).reject { |line| line.strip.empty? || line.start_with?('#') }
                     .to_h { |line| file, hash = line.split(' ', 3); [file, hash] }
    end

    def copy_read?(file) = copy_reads[file.relative_path_from(root).to_s] == copy_hash(file)

    def record_copy_read(file, model, result)
      line = [file.relative_path_from(root), copy_hash(file), Time.now.utc.strftime('%Y-%m-%d'), model, result].join(' ')
      File.open(copy_reads_file, 'a') { |io| io.puts(line) }
    end

    # ----------------------------------------------------- hooks

    # A site's own steps, which a subclass fills in. The parameters the
    # stylesheet gets beyond the kit's, made before the transform.
    def transform_params = []
    # After the transform: files of the site's own (a CLI's schema).
    def after_transform; end
    # Redirects of the site's own, beyond site.xml's <redirects>.
    def extra_redirects = {}
    # Files the pages' version hash covers beyond the kit's.
    def version_inputs = []
    # Assets of the site's own, after the kit's (assets!).
    def extra_assets(_assets); end
    # After the live examples are vendored, with the @tinyactors/wasm
    # version they pin (or nil).
    def after_live(_vendored); end
    # Content-Type and Cache-Control rules of the site's own for _headers.
    def extra_headers = ''
    # Directories of the build that are not pages of the site (an
    # application of their own): robots.txt disallows them, and they have
    # no Markdown for agents.
    def hidden_paths = config['copywriter'] ? ['/copywriter/'] : []

    # ----------------------------------------------------- the build

    # Writes the site into build/site: the pages, sitemap.xml, each page's
    # Markdown, llms.txt and llms-full.txt from the XSLT, robots.txt, and
    # assets/. The sources are valid already: the build task depends on
    # the validate task.
    def build!
      FileUtils.rm_rf(out)
      FileUtils.mkdir_p(out)
      packages!
      params = transform_params
      dates!
      @transform = ["--param=version=#{version}", "--param=dates=#{dates_file}", *params]
      transform!(out)
      after_transform
      redirects!
      schemas!
      security_txt!
      FileUtils.cp(ROOT.join('schema/audience.xsd'), out.join('audiences/audience.xsd'))
      FileUtils.cp(ROOT.join('schema/voice.xsd'), out.join('voices/voice.xsd'))
      FileUtils.cp(ROOT.join('schema/search.xsd'), out.join('search.xsd'))
      needs!
      assets!
      vendor!
      live!
      copywriter! if config['copywriter']
      puts "#{label}: built #{out.relative_path_from(root)} (#{out.glob('**/*').count(&:file?)} files)"
    end

    # The stylesheet over content/site.xml into `directory`, with the
    # parameters build! gave it (so after build!); `posts` is another
    # directory of posts whose pages join the site's: the kit's test builds
    # the example post of kit/test/news/ so, into a directory of its own.
    def transform!(directory, posts: nil)
      fail!('transform! runs after build!') unless @transform
      extra = posts ? ["--param=posts=file://#{posts.expand_path.to_s.chomp('/')}/"] : []
      run('sxml', 'transform', "--result-directory=#{directory}", *@transform, *extra, stylesheet, site_xml)
    end

    # _redirects (Cloudflare's static assets read it): site.xml's moved
    # addresses, the site's own, and every page's path without its trailing
    # slash to the path, permanently (the assets' own slash handling
    # answers it with a 307; Cloudflare applies _redirects first, whether
    # or not an asset matches).
    def redirects!
      moved = config['moved'].to_h.merge(extra_redirects)
      # A post taken off the site (its file removed) leaves its path in
      # published-urls.txt: it lands on the news.
      news_page = content.join('pages/news.xml')
      news = news_page.file? && news_page.read[/<page\b[^>]*\bpath="([^"]+)"/, 1]
      gone = news ? (published_paths.grep(%r{\A#{Regexp.escape(news)}[a-z0-9-]+/\z}) - sitemap_paths).to_h { |path| [path, news] } : {}
      moved = moved.merge(gone)
      slashless = sitemap_paths.select { |path| path.end_with?('/') && path != '/' }.to_h { |path| [path.delete_suffix('/'), path] }
      out.join('_redirects').write(moved.merge(slashless) { |from| fail!("_redirects: #{from} is both moved and a page") }
                                        .map { |from, to| "#{from} #{to} 301\n" }.join)
    end

    # The paths sitemap.xml lists, in its order.
    def sitemap_paths = out.join('sitemap.xml').read.scan(%r{<loc>#{Regexp.escape(origin)}([^<]*)</loc>}).flatten

    # Every URL path the sitemap has ever held, one a line (# a comment):
    # append-only, so the test sees a published URL that stops working.
    def published_file = root.join('published-urls.txt')
    def published_paths = published_file.readlines(chomp: true).map(&:strip).reject { |line| line.empty? || line.start_with?('#') }

    # When each page's content last changed, for sitemap.xml's <lastmod>:
    # the date of the last commit that touched its content file (the
    # changelog page's also its packages' changelogs), or today when the
    # file has changes no commit holds; site.xml's for the pages it makes
    # (the namespaces'). Written to build/dates.xml for the stylesheet.
    def dates_file = build.join('dates.xml')

    def dates!
      today = Time.now.utc.strftime('%Y-%m-%d')
      date = lambda do |files|
        files.map do |file|
          relative = file.expand_path.relative_path_from(REPO).to_s
          changed, = capture('git', 'status', '--porcelain', '--', relative, chdir: REPO)
          committed, = capture('git', 'log', '-1', '--format=%cs', '--', relative, chdir: REPO)
          changed.strip.empty? && !committed.strip.empty? ? committed.strip : today
        end.max
      end
      changelogs = config['changelogs'].map { |file| content.join(file) }
      rows = documents.drop(1).filter_map do |document|
        text = document.read
        path = text[/<page\b[^>]*\spath="([^"]+)"/, 1] or next
        %(  <page path="#{path}" date="#{date.call([document, *(text.include?('<changelog') ? changelogs : [])])}"/>\n)
      end
      FileUtils.mkdir_p(build)
      dates_file.write(%(<dates site="#{date.call([site_xml])}">\n#{rows.join}</dates>\n))
    end

    # The schemas the site's documents name, served where their names say:
    # the content's at /schemas/site.xsd; a site's own schema extends the
    # kit's, which is served beside it as /schemas/kit.xsd.
    def schemas!
      FileUtils.mkdir_p(out.join('schemas'))
      kit = ROOT.join('schema/site.xsd')
      if schema == kit
        FileUtils.cp(kit, out.join('schemas/site.xsd'))
      else
        out.join('schemas/site.xsd').write(schema.read.sub(%(schemaLocation="#{kit.relative_path_from(schema.dirname)}"), 'schemaLocation="kit.xsd"'))
        FileUtils.cp(kit, out.join('schemas/kit.xsd'))
      end
    end

    # /.well-known/security.txt (RFC 9116): where to report a
    # vulnerability, the repository's private security advisories,
    # expiring a year after the build.
    def security_txt!
      source = config['source']
      fail!('site.xml: no packages source') if source.empty?
      expires = (Time.now.utc + (365 * 24 * 60 * 60)).strftime('%Y-%m-%dT%H:%M:%SZ')
      FileUtils.mkdir_p(out.join('.well-known'))
      out.join('.well-known/security.txt').write(<<~SECURITY)
        Contact: #{source}/security/advisories/new
        Expires: #{expires}
        Canonical: #{origin}/.well-known/security.txt
        Preferred-Languages: en
      SECURITY
    end

    # The needs report (kit/render/needs.xq) into build/needs.json, not
    # published: for each audience's need, the pages and sections that
    # answer it, and the needs none does, which are the editors' work list.
    # The build prints the counts and never fails on an unanswered need.
    def needs!
      report, error = Kit.xquery(ROOT.join('render/needs.xq'), site_xml)
      fail!("kit/render/needs.xq failed:\n#{error}") if error
      build.join('needs.json').write(JSON.generate(report))
      report['audiences'].each do |audience|
        puts "#{label}: #{audience['id']}: #{audience['answered']} of #{audience['needs'].size} needs answered"
      end
      puts "#{label}: unanswered needs (build/needs.json): #{report['unanswered'].join(', ')}" unless report['unanswered'].empty?
    end

    # The components of the kit and of the site, served at /assets/components/.
    def components = [*ROOT.glob('components/*.mjs'), *root.glob('components/*.mjs')]

    # What the pages append to the URLs of the stylesheet and the scripts
    # (`?v=`): a hash of what they are built from, so a deploy that changes
    # one is fetched anew whatever a cache kept.
    def version
      inputs = [*components, *version_inputs, root.join('style/site.css'), site_xml, TOKENS, *ROOT.glob('style/*.css'),
                DESIGN.join(DESIGN_FONTS), *DESIGN_STYLES.map { |path| DESIGN.join(path) }].select(&:file?).sort
      Digest::SHA256.hexdigest(inputs.map { |file| "#{file.basename}\0#{file.read}" }.join("\0"))[0, 12]
    end

    # One stylesheet: the design system's fonts, its tokens from
    # kit/design/tokens.xml with the site's own (site.xml's <design>) after
    # them, its element defaults and components, then the kit's styles,
    # then the site's own. And the fonts and the brand files the pages name.
    def assets!
      assets = out.join('assets')
      FileUtils.mkdir_p(assets.join('brand'))
      from_design = ->(path) { "/* #{path}, from the design system */\n#{DESIGN.join(path).read.gsub(%r{url\('\.\./assets/fonts/([^']+)'\)}, "url('/assets/fonts/\\1')").strip}\n" }
      parts = [from_design.call(DESIGN_FONTS),
               "/* the design tokens (kit/design/tokens.xml) */\n#{Kit.tokens_css(Kit.tokens)}",
               *(config['design'].empty? ? [] : ["/* this site's tokens (site.xml, <design>) */\n#{Kit.tokens_css(config['design'])}"]),
               *DESIGN_STYLES.map(&from_design),
               *STYLES.map { |name| ROOT.join('style', "#{name}.css").read },
               *[root.join('style/site.css')].select(&:file?).map(&:read)]
      assets.join('site.css').write(parts.join("\n"))
      extra_assets(assets)
      FileUtils.cp_r(DESIGN.join('assets/fonts'), assets.join('fonts'))
      # The content's images (an author's portrait), served at /assets/images/.
      FileUtils.cp_r(content.join('images'), assets.join('images')) if content.join('images').directory?
      # The demos' videos and posters, served at /assets/videos/.
      FileUtils.cp_r(content.join('videos'), assets.join('videos')) if content.join('videos').directory?
      FileUtils.mkdir_p(assets.join('platforms'))
      ROOT.glob('icons/platforms/*.svg').each { |file| FileUtils.cp(file, assets.join('platforms')) }
      config['brand'].each { |file| FileUtils.cp((file['from'] == 'site' ? root : DESIGN).join(file['src']), assets.join('brand', file['name'])) }
      hidden = hidden_paths.map { |path| "Disallow: #{path}\n" }.join
      out.join('robots.txt').write("User-agent: *\nAllow: /\n#{hidden}\nSitemap: #{origin}/sitemap.xml\n")
      # Only the fonts are cached long: their names never change content.
      # Everything else keeps Cloudflare's default (revalidated by its
      # ETag), so a deploy is seen at once, and a response from before it
      # (a 404 of a file the deploy adds) is never kept. The site for
      # agents (llms.txt, each page's Markdown) is UTF-8 text, and each
      # page's Markdown says so with its type; each feed is Atom.
      feeds = out.glob('**/feed.xml').map { |file| "/#{file.relative_path_from(out)}" }.sort
      out.join('_headers').write(<<~HEADERS + feeds.map { |feed| "#{feed}\n  Content-Type: application/atom+xml; charset=utf-8\n" }.join + extra_headers)
        /assets/fonts/*
          Cache-Control: public, max-age=31536000, immutable
        /*.md
          Content-Type: text/markdown; charset=utf-8
        /llms.txt
          Content-Type: text/plain; charset=utf-8
        /llms-full.txt
          Content-Type: text/plain; charset=utf-8
      HEADERS
    end

    # The site's packages (and the build's own), installed before the
    # transform and vendor!: installed again whenever one is missing or at
    # another version than package.json pins, so a checkout with an older
    # node_modules builds too.
    def packages!
      return unless root.join('package.json').file?

      manifest = JSON.parse(root.join('package.json').read)
      pinned = manifest.fetch('dependencies', {}).merge(manifest.fetch('devDependencies', {}))
      current = pinned.all? do |name, version|
        installed = root.join('node_modules', name, 'package.json')
        installed.file? && JSON.parse(installed.read)['version'] == version
      end
      run('npm', 'ci', '--no-audit', '--no-fund') unless current
    end

    # A vendored package's files (its `files` globs) copied to vendor/<id>/.
    def vendor_package(source, package)
      package['files'].flat_map { |glob| source.glob(glob) }.select(&:file?).each do |file|
        target = out.join('vendor', package['id'], file.relative_path_from(source))
        FileUtils.mkdir_p(target.dirname)
        FileUtils.cp(file, target)
      end
    end

    # The browser dependencies the pages load (site.xml's <vendor>), from
    # package.json and its lockfile, each copied to vendor/<id>/: only what
    # a browser loads and its licence. The pages' import map names their
    # entry points. A package `from="live"` is vendored by live!.
    def vendor!
      config['vendor'].reject { |package| package['from'] == 'live' }.each do |package|
        source = root.join('node_modules', package['name'])
        fail!("#{package['name']} is not installed (npm ci in #{label}/)") unless source.directory?
        vendor_package(source, package)
      end
      # The charts a page shows as a diagram, and the pictures a page shows
      # (<drawing src>), are served beside their examples.
      examples.glob('**/*.{scxml,svg}').reject { |file| file.to_s.include?('/node_modules/') }.each do |file|
        target = out.join('examples', file.relative_path_from(examples))
        FileUtils.mkdir_p(target.dirname)
        FileUtils.cp(file, target)
      end
      # Any example file linked as an inline source popover (<link source="...">)
      # is served beside its example so the popover can fetch it and links! checks it.
      documents.flat_map { |document| document.read.scan(/\bsource="[^"]*examples\/([^"]+)"/).flatten }.uniq.each do |rel|
        file = examples.join(rel)
        next unless file.file?

        target = out.join('examples', rel)
        FileUtils.mkdir_p(target.dirname)
        FileUtils.cp(file, target)
      end
    end

    # What the live examples need in the browser: the components, each
    # example a page runs (its modules and charts), and the packages
    # vendored `from="live"`, at the version the examples' lockfiles pin,
    # which the pages' import map names.
    def live!
      FileUtils.mkdir_p(out.join('assets/components'))
      components.each { |file| FileUtils.cp(file, out.join('assets/components')) }
      names = documents.flat_map { |document| document.read.scan(/<(?:live|playground)\s[^>]*src="[^"]*examples\/([^\/"]+)\//).flatten }.uniq
      live_packages = config['vendor'].select { |package| package['from'] == 'live' }
      versions = {}
      names.each do |name|
        dir = examples.join(name)
        run('npm', 'ci', '--no-audit', '--no-fund', chdir: dir) unless dir.join('node_modules/.package-lock.json').file?
        FileUtils.mkdir_p(out.join('examples', name))
        # its modules and charts, and those under a charts/ beside them,
        # and the data a page fetches beside its module (.json, .xml,
        # .snapshot, .wasm)
        files = dir.glob('{*,charts/**/*}.{mjs,scxml}') + dir.glob('*.{json,xml,snapshot,wasm}').reject { |file| file.basename.to_s.start_with?('package') }
        files.each do |file|
          target = out.join('examples', name, file.relative_path_from(dir))
          FileUtils.mkdir_p(target.dirname)
          FileUtils.cp(file, target)
        end
        live_packages.each do |package|
          source = dir.join('node_modules', package['name'])
          next unless source.directory? # a program that does not use it

          version = JSON.parse(source.join('package.json').read)['version']
          seen = versions[package['name']]
          fail!("examples/#{name} uses #{package['name']} #{version}, another example #{seen}") if seen && seen != version
          next if seen

          versions[package['name']] = version
          vendor_package(source, package)
        end
      end
      wasm = versions['@tinyactors/wasm']
      puts "#{label}: #{names.size} live examples#{", @tinyactors/wasm #{wasm}" if wasm}" unless names.empty?
      after_live(wasm)
    end

    # The copywriter's build's site/ at /copywriter/: the page, the widget
    # a page loads on a device that turned it on, the extension's ZIP.
    def copywriter!
      run('mise', 'run', 'build', chdir: COPYWRITER)
      FileUtils.cp_r(COPYWRITER.join('dist/site'), out.join('copywriter'))
    end

    # A deterministic .tar.gz of build/site as `<label>-<version>/`: sorted
    # entries, one mtime (the release commit's), owner and group 0, no name
    # or time in the gzip header, so the same commit packs the same bytes.
    def tarball!(version, out_dir, epoch)
      staging = build.join('release', 'staging')
      FileUtils.rm_rf(staging)
      FileUtils.mkdir_p(staging)
      name = "#{label}-#{version}"
      FileUtils.cp_r(out, staging.join(name))
      tar = Toolchain::Tool[:tar].run('--sort=name', "--mtime=@#{epoch}", '--owner=0', '--group=0', '--numeric-owner',
                                      '--mode=u=rwX,go=rX', '--format=gnu', '-C', staging, '-cf', '-', name, binary: true)
      file = out_dir.join("#{name}.tar.gz")
      file.binwrite(Toolchain::Tool[:gzip].run('-n', '-9', stdin: tar, binary: true))
      FileUtils.rm_rf(staging)
      file
    end
  end
end
