# frozen_string_literal: true

require 'open3'
require 'pathname'
require_relative '../tinyscript'
require_relative 'workspace'

module Tinyscript
  # Architectural audits (docs/audits/<subject>-<sha>.xml): schema validation,
  # XQuery queries, and Markdown rendering via sxml.
  module Audits
    DIR = Tinyscript::ROOT.join('docs/audits')
    SCHEMA = DIR.join('audit.xsd')
    QUERY = DIR.join('query.xq')
    RENDER = DIR.join('render.xq')

    class Error < StandardError; end

    module_function

    def sxml
      workspace = Tinyscript::Workspace.find(Tinyscript::CHECKOUT)
      Tinyscript.sxml(workspace)
    end

    def all
      DIR.glob('*.xml').sort
    end

    # Resolves an audit argument: an existing path, an id (compiler-d1169c6c),
    # a unique prefix (compiler), or nil for the newest audit file.
    def file(name = nil)
      if name.nil? || name.empty?
        files = all
        raise Error, "no audit files in #{relative(DIR)}" if files.empty?

        return files.last
      end

      cwd = ENV.fetch('MISE_ORIGINAL_CWD', Dir.pwd)
      candidate = Pathname.new(name).expand_path(cwd)
      return candidate if candidate.file?

      by_name = DIR.join(name.end_with?('.xml') ? name : "#{name}.xml")
      return by_name if by_name.file?

      matches = all.select { |path| path.basename('.xml').to_s.start_with?(name) }
      return matches.first if matches.size == 1
      raise Error, "#{name} matches multiple audits: #{matches.map(&:basename).join(', ')}" if matches.size > 1

      raise Error, "no audit matching #{name} in #{relative(DIR)}"
    end

    # Finds the audit file holding an element with @id = `id`.
    def holding(id, name = nil)
      return file(name) unless name.nil? || name.empty?

      found = all.select { |path| query(path, action: 'find', id: id).strip == 'yes' }
      raise Error, "no audit holds an entry with id #{id}" if found.empty?
      raise Error, "#{id} appears in #{found.map(&:basename).join(' and ')}: name the audit" if found.size > 1

      found.first
    end

    def relative(path)
      path.relative_path_from(Tinyscript::ROOT).to_s
    end

    def run_sxml(*arguments)
      output, errors, status = Open3.capture3(sxml, *arguments.map(&:to_s), chdir: Tinyscript::ROOT.to_s)
      raise Error, (errors.empty? ? output : errors).strip unless status.success?

      output
    end

    def problems(path)
      output, errors, status = Open3.capture3(sxml, 'validate', "--schema=#{SCHEMA}", path.to_s, chdir: Tinyscript::ROOT.to_s)
      return [] if status.success?

      (output + errors).lines.map(&:chomp).reject(&:empty?)
    end

    def query(path, **params)
      args = ['xquery', '--method=text', "--context-item=#{path}"]
      params.each { |key, value| args << "--param=#{key}=#{value}" unless value.nil? }
      args << QUERY
      run_sxml(*args)
    end

    def render(path, level: 'summary', entry: '')
      args = ['xquery', '--method=text', "--context-item=#{path}", "--param=level=#{level}"]
      args << "--param=entry=#{entry}" unless entry.nil? || entry.empty?
      args << RENDER
      run_sxml(*args)
    end

    def task
      output = yield
      print output if output.is_a?(String)
    rescue Error => e
      warn "audit: #{e.message}"
      exit 1
    end
  end
end
