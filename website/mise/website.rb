# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'forwardable'
require 'json'
require 'pathname'
require 'toolchain'
require_relative '../kit/lib/kit'

# tinyactors.dev on the site kit (kit/lib/kit.rb): what only this site has
# beyond the kit's build (the CLI section, the API references, the
# presence ants, the home page's motion, the C examples), and the names
# the website's tasks use. Everything about the build that a setting says
# is in content/site.xml's <build>.
module Website
  ROOT = Pathname.new(__dir__).join('..').expand_path
  REPO = Kit::REPO
  CONTENT = ROOT.join('content')
  SCHEMA = ROOT.join('schema/site.xsd')
  STYLESHEET = ROOT.join('render/site.xsl')
  BUILD = ROOT.join('build')
  SITE = BUILD.join('site')
  EXAMPLES = ROOT.join('examples')
  DESIGN = Kit::DESIGN
  WRANGLER = Kit::WRANGLER
  DATES = BUILD.join('dates.xml')
  PUBLISHED = ROOT.join('published-urls.txt')
  COPY_READS = ROOT.join('copy-reads.txt')

  # Presence's browser side (docs/presence.md): its modules and chart, and
  # the ant's gait from the ant-animation skill, its one copy; and the
  # world and the visitor's chart, which the home page's ants run in the
  # page (examples/hero-ants).
  PRESENCE = ROOT.join('presence')
  PRESENCE_BROWSER = [PRESENCE.join('client.mjs'), PRESENCE.join('layer.mjs'), PRESENCE.join('link.scxml'),
                      PRESENCE.join('world.mjs'), PRESENCE.join('visitor.scxml'), PRESENCE.join('food.mjs'),
                      ROOT.join('.agents/skills/ant-animation/scripts/ant.mjs'),
                      ROOT.join('.agents/skills/ant-animation/scripts/rig.mjs')].freeze
  # The home page's motion, served at /assets/homepage/.
  MOTION = ROOT.join('demos/homepage-motion')
  # The soak's dashboard (tools/soak/web), served read-only at /watch/ and
  # fed by the presence server (docs/presence.md, "Watching the soak").
  SOAK_WEB = REPO.join('tools/soak/web')

  # The kit's site, with tinyactors.dev's hooks.
  class Site < Kit::Site
    # The CLI section's pages are made from the released command
    # (mise/cli.rb); the API references from the packages the examples
    # pin (mise/api.rb).
    def transform_params
      @cli = CLI::PAGE.file?
      cli = @cli ? ["--param=cli=#{CLI.capture!.to_path}"] : []
      api = API.packages.empty? ? [] : ["--param=api=#{API.capture!.to_path}"]
      [*cli, *api]
    end

    # The CLI's served files under its commands page, and its JSON Schema
    # at the path of its "$id" too.
    def after_transform
      return unless @cli

      CLI.serve!(out)
      run_schema = out.glob('cli/**/run.schema.json').first or return
      id = JSON.parse(run_schema.read)['$id'] or fail!("#{run_schema.relative_path_from(out)}: no $id")
      target = out.join(URI(id).path.delete_prefix('/'))
      FileUtils.mkdir_p(target.dirname)
      FileUtils.cp(run_schema, target) unless target == run_schema
    end

    # Each command's page from /cli/<command>/ to /cli/commands/<command>/.
    def extra_redirects = @cli ? CLI.commands.to_h { |command| ["/cli/#{command}/", "/cli/commands/#{command}/"] } : {}

    def version_inputs = [*PRESENCE_BROWSER, *MOTION.glob('*.{mjs,css,json,scxml,svg,webp,woff2}')]

    def extra_assets(assets)
      FileUtils.mkdir_p(assets.join('homepage'))
      FileUtils.cp(MOTION.glob('*.{mjs,css,json,scxml,svg,webp,woff2}'), assets.join('homepage'))
      watch!
    end

    # /watch/ is the soak's live view, not a page of the site: no sitemap,
    # no Markdown, disallowed in robots.txt and marked noindex.
    def hidden_paths = [*super, '/watch/']
    def extra_headers = "/watch/*\n  X-Robots-Tag: noindex\n"

    # The soak dashboard into /watch/, its paths the site's, its data-watch
    # the presence server's /soak WebSocket (content/site.xml, <presence>).
    def watch!
      server = site_xml.read[/<presence server="([^"]+)"/, 1] or fail!('/watch/ needs <presence server> in site.xml')
      dir = out.join('watch')
      FileUtils.mkdir_p(dir)
      html = SOAK_WEB.join('index.html').read
      { '<html lang="en">' => %(<html lang="en" data-watch="#{server}/soak">),
        '<meta charset="utf-8">' => %(<meta charset="utf-8">\n  <meta name="robots" content="noindex">),
        'href="/favicon.svg"' => 'href="/assets/brand/favicon.svg"',
        'src="/assets/logo-mark.svg"' => 'src="/assets/brand/logo-mark.svg"',
        '<title>tinyactors · soak fuel gauges</title>' => '<title>tinyactors · watch the soak</title>' }.each do |from, to|
        html.include?(from) or fail!("tools/soak/web/index.html: no #{from}")
        html = html.sub(from, to)
      end
      dir.join('index.html').write(html.gsub('"/web/', '"/watch/'))
      FileUtils.cp([SOAK_WEB.join('app.js'), SOAK_WEB.join('style.css')], dir)
    end

    # Presence's browser side into assets/presence/, beside the
    # @tinyactors/wasm the live examples vendor, which its chart runs on.
    def after_live(vendored)
      return unless site_xml.read.include?('<presence ')
      fail!('presence needs @tinyactors/wasm, which only a live example vendors') unless vendored
      FileUtils.mkdir_p(out.join('assets/presence'))
      PRESENCE_BROWSER.each { |file| FileUtils.cp(file, out.join('assets/presence')) }
    end
  end

  extend SingleForwardable

  def self.site = (@site ||= Site.new(ROOT))

  def_delegators :site, :fail!, :run, :capture, :download, :documents, :validate!, :build!, :transform!,
                 :sitemap_paths, :published_paths, :page_id, :markdown_of, :audiences_of,
                 :copy_documents, :copy_hash, :copy_reads, :copy_read?, :record_copy_read, :tarball!

  # The origin the site is served from, and the www host, which redirects
  # to it (content/site.xml's origin and alias).
  ORIGIN = site.origin
  ALIAS = site.alias_origin

  # The C libraries an example's main.c links, in link order: the
  # ECMAScript datamodel and the runtime leave libtinyactors's API undefined.
  C_LIBRARIES = %w[tinyactors_datamodel_ecmascript tinyactors_runtime tinyactors].freeze

  # The C libraries of tinyactors-core's newest release, for this machine:
  # each tarball checked against the release's SHA256SUMS and unpacked once
  # into build/c/<version>/<target>/<library>/ (include/ and lib/), as a
  # reader who installs them has them.
  def self.c_release
    version = REPO.join('tinyactors-core/CHANGELOG.md').read[/^## \[([^\]]+)\] - /, 1]
    target = Toolchain::Host.current.target.name
    dir = BUILD.join('c', version, target)
    return dir if C_LIBRARIES.all? { |library| dir.join(library, 'lib', "lib#{library}.a").file? }

    base = "https://github.com/tinyactors-dev/tinyactors-core/releases/download/v#{version}/"
    sums = download("#{base}SHA256SUMS").lines.to_h { |line| line.split.reverse }
    C_LIBRARIES.each do |library|
      name = "#{library}-#{version}-#{target}.tar.gz"
      tarball = download(base + name)
      fail!("#{name}: its SHA-256 is not the release's") unless Digest::SHA256.hexdigest(tarball) == sums[name]
      FileUtils.mkdir_p(dir.join(library))
      Toolchain::Tool[:tar].run('-xz', '--strip-components=1', '-C', dir.join(library), stdin: tarball, binary: true)
    end
    dir
  end

  # An example's C program, its main.c and the other .c files beside it,
  # built against c_release with the pinned clang (warnings are errors)
  # into build/c/programs/<name>.
  def self.c_program(dir, name)
    release = c_release
    flags = ['-std=c11', '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
             *C_LIBRARIES.map { |library| "-I#{release.join(library, 'include')}" }]
    libraries = C_LIBRARIES.map { |library| release.join(library, 'lib', "lib#{library}.a").to_s }
    into = BUILD.join('c', 'programs', name)
    sources = dir.glob('*.c').sort.map(&:to_s)
    Toolchain::Target.host.program([*sources, *libraries, '-lm'], into: into.to_s, flags: flags)
    into
  end
end

require_relative 'cli'
require_relative 'api'
