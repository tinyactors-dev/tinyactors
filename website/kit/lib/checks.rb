# frozen_string_literal: true

require 'json'
require 'time'

# What every site's test checks of its build (kit/README.md, "Checks"):
# links and anchors, the site for agents, page kinds and audiences,
# published URLs, sitemap dates and security.txt. A site's test builds,
# then runs `Kit::Checks.new(site, failures).all!` and its own checks
# after it, with `pages`, `ids` and `resolve` to share.
module Kit
  class Checks
    attr_reader :site, :failures

    def initialize(site, failures)
      @site = site
      @failures = failures
    end

    def out = site.out
    def origin = site.origin
    def say(line) = puts("#{site.label}: #{line}")

    # Every HTML page of the build, by its file.
    def pages = (@pages ||= out.glob('**/*.html').to_h { |file| [file, file.read] })

    # The ids of a page's elements: what an #anchor can name.
    def ids(file) = pages.fetch(file, '').scan(/\sid="([^"]+)"/).flatten

    # The file a path names: "/x/" is x/index.html; "/x" the file x, x.html
    # ("/ns/site") or x/index.html.
    def resolve(path)
      file = out.join(path.delete_prefix('/'))
      [path.end_with?('/') ? file.join('index.html') : file, Pathname.new("#{file}.html"), file.join('index.html')].find(&:file?)
    end

    # The paths of pages marked preview: never indexed, never listed.
    def preview_paths
      @preview_paths ||= begin
        paths = site.documents.filter_map do |document|
          tag = document.read[/<page\s[^>]+>/]
          tag[/\spath="([^"]+)"/, 1] if tag&.match?(/\spreview="(?:true|1)"/)
        end
        paths + site.site_xml.read.scan(/\spreview-path="([^"]+)"/).flatten
      end
    end

    # Each check; `extra_fences` (a block) counts the code blocks of a
    # page's content the kit does not see (tinyactors.dev's API references).
    def all!(&extra_fences)
      links!
      agents!(&extra_fences)
      purposes!
      search!
      published!
      lastmods!
      security_txt!
    end

    # Every link and asset a page names on this site resolves to a file of
    # the build, and every #anchor to an id there.
    def links!
      count = 0
      pages.each do |file, html|
        # attributes of the page's tags only: a code block's text (an SCXML
        # <invoke src="...">) is escaped, so its "<" opens no tag
        html.scan(/<[a-zA-Z][^>]*>/).flat_map { |tag| tag.scan(/\s(?:href|src|srcset|data-src)="([^"]*)"/).flatten }.each do |url|
          next if url.match?(%r{\A[a-z]+:}) # another site's: not checked here

          count += 1
          path, anchor = url.split('#', 2)
          path = path.sub(/\?.*/, '') # a version query names the same file
          target = path.empty? ? file : resolve(path)
          if target.nil?
            failures << "#{file.relative_path_from(out)}: #{url}: no such file in the build"
          elsif anchor && !ids(target).include?(anchor)
            failures << "#{file.relative_path_from(out)}: #{url}: no id #{anchor.inspect} there"
          end
        end
      end
      say "#{count} links and assets in #{pages.size} pages resolve"
    end

    # The site for agents (kit/render/markdown.xsl): every page but the 404
    # has its Markdown beside its HTML, which names it; llms.txt lists
    # public pages once; every link of the site's own origin in llms.txt,
    # llms-full.txt and the Markdown resolves to a file of the build, and
    # its #anchor to an id there (a Markdown file's ids are its <a id>
    # anchors); and each page's Markdown holds a fence for every code block
    # and prompt of its content. The site's hidden paths (/copywriter/,
    # the copywriter's own page) are not indexed: no Markdown.
    def agents!
      hidden = ->(file) { site.hidden_paths.any? { |path| "/#{file.relative_path_from(out)}".start_with?(path) } }
      markdown = pages.keys.reject { |file| file.basename.to_s == '404.html' || hidden.call(file) }.to_h { |file| [file, file.sub_ext('.md')] }
      llms = out.join('llms.txt').read
      markdown.each do |html, md|
        name = md.relative_path_from(out)
        next failures << "#{name}: no Markdown beside #{html.basename}" unless md.file?

        failures << "#{html.relative_path_from(out)}: names no Markdown alternate" unless pages[html].include?(%(type="text/markdown" href="/#{name}"))
        path = "/#{name}".sub(%r{(?<=/)index\.md\z|\.md\z}, '')
        preview = preview_paths.include?(path) || path.start_with?('/preview/')
        noindex = pages[html].include?('<meta name="robots" content="noindex"')
        failures << "#{name}: robots noindex must match the preview flag" if preview != noindex
        count = llms.scan("](#{origin}/#{name})").size
        expected = preview ? 0 : 1
        failures << "llms.txt: lists #{name} #{count} times, expected #{expected}" unless count == expected
      end
      md_ids = ->(file) { file.extname == '.md' ? file.read.scan(/<a id="([^"]+)"><\/a>/).flatten : ids(file) }
      links = 0
      [out.join('llms.txt'), out.join('llms-full.txt'), *markdown.values.select(&:file?)].each do |file|
        file.read.scan(/\]\((#{Regexp.escape(origin)}[^)\s]*)\)|<(#{Regexp.escape(origin)}[^>\s]*)>/).flatten.compact.each do |url|
          links += 1
          path, anchor = url.delete_prefix(origin).split('#', 2)
          target = out.join(path.delete_prefix('/'))
          target = target.join('index.html') if path.end_with?('/')
          if !target.file?
            failures << "#{file.relative_path_from(out)}: #{url}: no such file in the build"
          elsif anchor && !md_ids.call(target).include?(anchor)
            failures << "#{file.relative_path_from(out)}: #{url}: no id #{anchor.inspect} there"
          end
        end
      end
      fences = 0
      site.documents.each do |document|
        text = document.read
        path = text[/<page\b[^>]*\spath="([^"]+)"/, 1] or next
        next if path == '/404'

        base = "#{path.delete_prefix('/')}#{'index' if path.end_with?('/')}"
        md = out.join("#{base}.md")
        next unless md.file?

        prompts = text.scan(/<prompt(?:\s|>)/).size
        want = text.scan(/<code\s[^>]*language="/).size + prompts + (block_given? ? yield(text) : 0)
        if prompts.positive? && !out.join("#{base}.html").read.include?('/assets/components/copy.mjs')
          failures << "#{path}: has a prompt but loads no copy component"
        end
        got = md.read.scan(/^(`{3,})[a-z]/).size
        fences += got
        failures << "#{md.relative_path_from(out)}: #{got} fenced blocks, but #{document.basename} has #{want} code blocks and prompts" unless got == want
      end
      say "#{markdown.size} pages have their Markdown; public pages are listed once in llms.txt; " \
          "#{links} links for agents resolve; #{fences} code blocks and prompts fenced"
    end

    # Audiences and page kinds (website/README.md, "Audiences and page
    # kinds"): each page with a purpose has its <meta name="page-kind"> and
    # one <link rel="audience"> per audience, in its order; no page carries
    # the content's answers (they stay in content/); every audience file
    # the build wrote, and the index, validates against the published
    # audiences/audience.xsd; and every file a page links to is one of
    # them. Each such page links one voice, a file of voices/ for its kind,
    # and every voice file and the index validate against voices/voice.xsd.
    PURPOSES_QUERY = <<~XQUERY
      declare namespace s = "https://www.tinyactors.dev/ns/site";
      array { for $page in /s:site/s:pages/s:page ! doc(resolve-uri(@src, base-uri(/s:site)))/s:page[s:purpose]
              return map { 'path': string($page/@path), 'kind': string($page/s:purpose/@kind),
                           'for': array { tokenize($page/s:purpose/@for) } } }
    XQUERY

    def purposes!
      json, ok = site.capture('sxml', 'xquery', "--context-item=#{site.site_xml}", '--method=json', "--expression=#{PURPOSES_QUERY}")
      site.fail!("reading the pages' purposes failed:\n#{json}") unless ok
      audience_dir = out.join('audiences')
      audience_files = audience_dir.glob('*.xml').sort
      report, ok = site.capture('sxml', 'validate', "--schema=#{audience_dir.join('audience.xsd')}", *audience_files)
      failures << "audiences/: not valid against audiences/audience.xsd:\n#{report}" unless ok && audience_files.size > 1
      voice_dir = out.join('voices')
      voice_files = voice_dir.glob('*.xml').sort
      report, ok = site.capture('sxml', 'validate', "--schema=#{voice_dir.join('voice.xsd')}", *voice_files)
      failures << "voices/: not valid against voices/voice.xsd:\n#{report}" unless ok && voice_files.size > 1
      purposes = JSON.parse(json)
      linked = 0
      purposes.each do |purpose|
        file = out.join("#{purpose['path'].delete_prefix('/')}#{'index' if purpose['path'].end_with?('/')}.html")
        html = file.read
        name = file.relative_path_from(out)
        failures << "#{name}: no <meta name=\"page-kind\" content=\"#{purpose['kind']}\">" unless html.include?(%(<meta name="page-kind" content="#{purpose['kind']}">))
        hrefs = html.scan(/<link rel="audience" href="([^"]+)">/).flatten
        want = purpose['for'].map { |id| "/audiences/#{id}.xml" }
        failures << "#{name}: links the audiences #{hrefs.inspect}, not #{want.inspect}" unless hrefs == want
        hrefs.each { |href| failures << "#{name}: #{href}: no such audience file" unless audience_dir.join(File.basename(href)).file? }
        voices = html.scan(/<link rel="voice" href="([^"]+)">/).flatten
        failures << "#{name}: links #{voices.size} voices, not one" unless voices.size == 1
        voices.each do |href|
          voice = voice_dir.join(File.basename(href))
          if !voice.file? then failures << "#{name}: #{href}: no such voice file"
          elsif !voice.read.match?(/kinds="[^"]*\b#{Regexp.escape(purpose['kind'])}\b/) then failures << "#{name}: #{href} is not a voice for #{purpose['kind']} pages"
          end
        end
        linked += hrefs.size
        failures << "#{name}: publishes the content's answers (data-answers, data-kind or page-answers)" if html.match?(/data-answers=|data-kind=|name="page-answers"/)
      end
      say "#{purposes.size} pages name their kind, their voice and #{linked} audience links; " \
          "#{audience_files.size} audience files valid against audience.xsd, #{voice_files.size} voice files against voice.xsd"
    end

    # Search index (/search.xml): validates strictly against /search.xsd via
    # sxml, indexes every public page (never previews or /404), and every
    # indexed page path and section #id resolves to a real anchor in the build.
    SEARCH_QUERY = <<~XQUERY
      declare namespace sr = "https://www.tinyactors.dev/ns/search";
      map {
        'scopes': count(/sr:search/sr:scope),
        'pages': array {
          for $p in /sr:search/sr:page
          return map {
            'path': string($p/@path),
            'sections': array { $p/sr:section/@id ! string(.) }
          }
        }
      }
    XQUERY

    def search!
      xml = out.join('search.xml')
      xsd = out.join('search.xsd')
      return failures << 'build/site/search.xml: missing' unless xml.file?
      return failures << 'build/site/search.xsd: missing' unless xsd.file?

      report, ok = site.capture('sxml', 'validate', "--schema=#{xsd}", xml.to_s)
      failures << "search.xml: not valid against search.xsd:\n#{report}" unless ok

      json, ok = site.capture('sxml', 'xquery', "--context-item=#{xml}", '--method=json', "--expression=#{SEARCH_QUERY}")
      return failures << "reading search.xml failed:\n#{json}" unless ok

      data = JSON.parse(json)
      sections = 0
      previews = preview_paths
      data['pages'].each do |entry|
        path = entry['path']
        failures << "search.xml: preview #{path} must not be indexed" if previews.include?(path)
        failures << 'search.xml: /404 must not be indexed' if path == '/404'
        target = resolve(path)
        unless target
          failures << "search.xml: #{path} does not resolve to a built page"
          next
        end
        page_ids = ids(target)
        entry['sections'].each do |sec_id|
          sections += 1
          failures << "search.xml: #{path}##{sec_id} has no matching id in #{target.relative_path_from(out)}" unless page_ids.include?(sec_id)
        end
      end
      say "search.xml valid against search.xsd (#{data['scopes']} scopes, #{data['pages'].size} pages, #{sections} sections)"
    end

    # Published URLs keep working (published-urls.txt): every path the
    # sitemap ever held is a page or file of the build, or a redirect of
    # _redirects to one; every path of this build's sitemap is in the file,
    # so a new page is added to it; and each page "/x/" has its "/x"
    # redirect, within Cloudflare's 2,000 static redirects.
    def published!
      redirects = out.join('_redirects').readlines(chomp: true).to_h { |line| line.split.first(2) }
      sitemap = site.sitemap_paths
      (sitemap & preview_paths).each { |path| failures << "sitemap.xml: preview #{path} must not be listed" }
      published = site.published_paths
      published.each do |path|
        next if resolve(path)

        target = redirects[path]
        if target.nil?
          failures << "published-urls.txt: #{path} is neither a page of the build nor a redirect of _redirects (site.xml, <redirects>)"
        elsif !resolve(target.split('#').first)
          failures << "published-urls.txt: #{path} redirects to #{target}, which is no file of the build"
        end
      end
      (sitemap - published).each { |path| failures << "published-urls.txt: lacks #{path}, which the sitemap lists: append it" }
      redirects.each { |from, to| failures << "_redirects: #{from} goes to #{to}, which is no file of the build" unless resolve(to.split('#').first) }
      sitemap.select { |path| path.end_with?('/') && path != '/' }.each do |path|
        failures << "_redirects: no 301 from #{path.delete_suffix('/')} to #{path}" unless redirects[path.delete_suffix('/')] == path
      end
      failures << "_redirects: #{redirects.size} redirects, more than Cloudflare's 2,000" if redirects.size > 2000
      say "#{published.size} published URLs resolve; the sitemap's #{sitemap.size} paths are among them; #{redirects.size} redirects land on files"
    end

    # sitemap.xml's <lastmod>: every page's, the date build/dates.xml gives
    # it, not after today.
    def lastmods!
      today = Time.now.utc.strftime('%Y-%m-%d')
      dates = site.dates_file.read.scan(/<page path="([^"]+)" date="([^"]+)"/).to_h
      lastmods = out.join('sitemap.xml').read.scan(%r{<loc>#{Regexp.escape(origin)}([^<]*)</loc>\s*(?:<lastmod>([^<]*)</lastmod>)?}).to_h
      lastmods.each do |path, date|
        if date.nil? || !date.match?(/\A\d{4}-\d{2}-\d{2}\z/) then failures << "sitemap.xml: #{path} has no <lastmod> date"
        elsif date > today then failures << "sitemap.xml: #{path}'s <lastmod> #{date} is after today"
        elsif dates[path] && dates[path] != date then failures << "sitemap.xml: #{path}'s <lastmod> is #{date}, build/dates.xml says #{dates[path]}"
        end
      end
      say "#{lastmods.size} sitemap entries have their <lastmod>"
    end

    # /.well-known/security.txt (RFC 9116): Contact, an Expires within a
    # year of now and after it, the Canonical URL of the file itself.
    def security_txt!
      security = out.join('.well-known/security.txt')
      return failures << 'build/site/.well-known/security.txt: missing' unless security.file?

      fields = security.read.lines.to_h { |line| line.chomp.split(': ', 2) }
      expires = begin
        Time.iso8601(fields['Expires'].to_s)
      rescue ArgumentError
        nil
      end
      failures << 'security.txt: no Contact' unless fields['Contact'].to_s.start_with?('https://')
      failures << "security.txt: Expires #{fields['Expires'].inspect} is not within the coming year" unless expires && expires > Time.now && expires <= Time.now + (366 * 24 * 60 * 60)
      failures << 'security.txt: Canonical is not its own URL' unless fields['Canonical'] == "#{origin}/.well-known/security.txt"
      failures << 'security.txt: no Preferred-Languages' unless fields['Preferred-Languages']
      say '/.well-known/security.txt has its Contact, Expires and Canonical'
    end
  end
end
