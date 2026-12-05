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
