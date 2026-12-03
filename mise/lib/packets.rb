# frozen_string_literal: true

# ADR work packets (docs/adr/NNNN-packets.xml): the files, and the sxml
# commands the packets:* tasks run over them. The schema, the rules and
# the queries are in docs/adr/packets/ (its README.md); this file only
# finds files and runs them.

require 'toolchain'

module Packets
  ROOT = Toolchain::ROOT
  ADR = ROOT.join('docs/adr')
  QUERIES = ADR.join('packets')
  SCHEMA = QUERIES.join('packets.xsd')
  RULES = QUERIES.join('packets.sch')

  class Error < StandardError; end

  module_function

  # Every packets file, by ADR number.
  def all = ADR.glob('[0-9][0-9][0-9][0-9]-packets.xml').sort

  # The packets file an argument names: an ADR number ("22", "0022") or a
  # path; none: the newest ADR's.
  def file(name = nil)
    return all.last || raise(Error, "no packets file in #{ADR.relative_path_from(ROOT)}") if name.nil? || name.empty?

    if name.match?(/\A\d+\z/)
      path = ADR.join(format('%04d-packets.xml', name.to_i))
      return path if path.file?

      raise Error, "ADR #{name} has no packets file (#{path.relative_path_from(ROOT)})"
    end
    path = Pathname.new(name).expand_path
    path.file? ? path : raise(Error, "#{name} is not a file")
  end

  # The packets file that holds element `id`, in the file `name` names, or
  # else in any packets file.
  def holding(id, name = nil)
    return file(name) unless name.nil? || name.empty?

    found = all.select { |path| query('find', path, id: id).strip == 'yes' }
    raise Error, "no packets file has an element with the id #{id}" if found.empty?
    raise Error, "#{id} is in #{found.map { |path| path.basename }.join(' and ')}: name the ADR" if found.size > 1

    found.first
  end

  def relative(path) = path.relative_path_from(ROOT).to_s

  # Runs docs/adr/packets/<name>.xq on `path`, with `params` as external
  # variables; answers its output, raises Error with sxml's message.
  def query(name, path, **params)
    sxml('xquery', "--context-item=#{path}", *params.map { |key, value| "--param=#{key}=#{value}" }, QUERIES.join("#{name}.xq"))
  end

  # The Markdown overview of `path`, from overview.xsl.
  def overview(path) = sxml('transform', QUERIES.join('overview.xsl'), path)

  # Where the overview of `path` is kept: docs/adr/NNNN-packets.md.
  def overview_file(path) = path.sub_ext('.md')

  # The problems XSD and Schematron find in `path`; none: [].
  def problems(path)
    out, err, status = Toolchain::Tool[:sxml].capture('validate', "--schema=#{SCHEMA}", "--schematron=#{RULES}", path, chdir: ROOT)
    status.success? ? [] : (out + err).lines.map(&:chomp).reject { |line| line.end_with?(' validates') || line.empty? }
  end

  def sxml(*arguments)
    out, err, status = Toolchain::Tool[:sxml].capture(*arguments.map(&:to_s), chdir: ROOT)
    raise Error, err.strip unless status.success?

    out
  end

  # Prints what a task's block answers, or its error, and exits.
  def task
    output = yield
    print output if output.is_a?(String)
  rescue Error => e
    warn e.message
    exit 1
  end
end
