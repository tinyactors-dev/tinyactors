# frozen_string_literal: true

require 'fileutils'
require 'json'
require 'pathname'
require_relative '../../../kit/lib/kit'

# tinyscript.tinyactors.dev on the site kit (website/kit/lib/kit.rb): what
# only this site has beyond the kit's build, the specification its
# reference is made from, read from git at the commit site.xml's <spec>
# names. The site's tasks call Tinyscript.site.
module Tinyscript
  ROOT = Pathname.new(__dir__).join('..').expand_path

  # What the site reads of site.xml's <spec>, as JSON (sxml xquery).
  SPEC_QUERY = <<~XQUERY
    declare namespace s = "https://www.tinyactors.dev/ns/site";
    let $spec := /s:site/s:spec
    return map { 'commit': string($spec/@commit), 'branch': string($spec/@branch),
                 'src': string($spec/@src), 'schema': string($spec/@schema) }
  XQUERY

  class Site < Kit::Site
    def spec = (@spec ||= read_spec)

    # The specification and its schema, as the build reads them: at
    # build/spec/, from git at the commit site.xml pins.
    def spec_dir = build.join('spec')
    def spec_file = spec_dir.join(File.basename(spec['src']))
    def spec_schema = spec_dir.join(File.basename(spec['schema']))

    # Writes the specification and its schema at the pinned commit into
    # build/spec/, fetching tinyscript's branch when this clone lacks the
    # commit (a clone of main alone).
    def spec!
      commit = spec['commit']
      _, present = capture('git', 'cat-file', '-e', "#{commit}^{commit}", chdir: Kit::REPO)
      unless present
        run('git', 'fetch', '--quiet', 'origin', spec['branch'], chdir: Kit::REPO)
        _, present = capture('git', 'cat-file', '-e', "#{commit}^{commit}", chdir: Kit::REPO)
        fail!("site.xml: <spec commit=\"#{commit}\"> is not on origin/#{spec['branch']}") unless present
      end
      FileUtils.mkdir_p(spec_dir)
      { spec['src'] => spec_file, spec['schema'] => spec_schema }.each do |path, file|
        text, ok = capture('git', 'show', "#{commit}:#{path}", chdir: Kit::REPO)
        fail!("site.xml: <spec>: #{path} is not in #{commit}:\n#{text}") unless ok
        file.write(text) unless file.file? && file.read == text
      end
    end

    # The playground's workloads (examples/playground/workloads.json):
    # tinyscript's benchmark programs at the pinned commit, each with the
    # instructions bench/RESULTS.md counted for tinyscript and upstream
    # QuickJS. The Makefile's BENCHMARKS lists the programs in the order
    # of the results' rows. A generator (export function*) is left out:
    # its harness drives it from outside, which a page cannot repeat.
    def workloads_file = root.join('examples/playground/workloads.json')

    def workloads
      commit = spec['commit']
      show = lambda do |path|
        text, ok = capture('git', 'show', "#{commit}:tinyscript/#{path}", chdir: Kit::REPO)
        fail!("#{path} is not in #{commit}:\n#{text}") unless ok
        text
      end
      results = show.call('bench/RESULTS.md')
      # the first table: its head, its rule, then its rows up to the first line that is not one
      table = results.lines.drop_while { |line| !line.start_with?('| ') }.take_while { |line| line.start_with?('|') }
      rows = table.drop(2).map { |line| line.split('|').map(&:strip).reject(&:empty?) }
      files = show.call('Makefile')[/^BENCHMARKS := (.+)$/, 1].split
      fail!("bench/RESULTS.md has #{rows.size} rows, the Makefile #{files.size} benchmarks") unless rows.size == files.size
      measured = results[/^At commit `([0-9a-f]+)`/, 1] or fail!('bench/RESULTS.md names no commit')
      list = files.zip(rows).filter_map do |file, (name, tinyscript, quickjs)|
        source = show.call(file)
        next if source.include?('export function*')

        { id: File.basename(file, '.js'), name: name, source: source,
          tinyscript: Integer(tinyscript.delete(',')), quickjs: Integer(quickjs.delete(',')) }
      end
      { commit: commit, measured: measured, workloads: list }
    end

    def workloads!
      workloads_file.dirname.mkpath
      data = workloads
      workloads_file.write("#{JSON.pretty_generate(data)}\n")
      puts "tinyscript: #{data[:workloads].size} workloads in #{workloads_file.relative_path_from(root)}"
    end

    # The content against this site's schema and the tokens against
    # theirs (the kit's), and the specification against its own schema.
    def sources
      spec!
      super.merge(spec_schema => [spec_file])
    end

    # The stylesheet reads the specification (render/site.xsl).
    def transform_params
      spec!
      ["--param=spec=#{spec_file.expand_path.to_s.then { |path| "file://#{path}" }}"]
    end

    def version_inputs = [root.join('render/site.xsl')]

    private

    def read_spec
      out, ok = capture('sxml', 'xquery', "--context-item=#{site_xml}", '--method=json', "--expression=#{SPEC_QUERY}")
      fail!("reading site.xml's <spec> failed:\n#{out}") unless ok
      JSON.parse(out)
    end
  end

  def self.site = (@site ||= Site.new(ROOT))
end
