# frozen_string_literal: true

require 'pathname'
require_relative 'cbor'

# The scenarios (suites/scenarios/README.md): a directory of documents in the
# W3C IRP notation and a steps.txt, read into the params of the driver's
# scenario.run (docs/driver.md, "Scenario steps").
module Scenarios
  ROOT = Pathname.new(__dir__).join('../suites/scenarios').expand_path

  # A line of steps.txt that is not a step.
  class Error < StandardError; end

  # The outcomes scenario.run answers (docs/driver.md).
  OUTCOMES = %w[pass fail compile timeout].freeze

  Scenario = Struct.new(:name, :directory) do
    # The documents' names, as steps.txt and <invoke src> use them.
    def documents = Dir[directory.join('*.txml').to_s].sort.map { |path| File.basename(path, '.txml') }

    # The files a `src` reads that are not charts (a portable module,
    # `*.mjs`): every file but the documents and steps.txt, sent as they are.
    def files
      Dir[directory.join('*').to_s].sort.map { |path| File.basename(path) }
                                   .reject { |name| name.end_with?('.txml') || name == 'steps.txt' }
    end

    def steps = Scenarios.steps(directory.join('steps.txt'))

    # The outcome it must end in, in `language`: its `expect` line's, else pass.
    def expected(language = nil) = Scenarios.expected(directory.join('steps.txt'), language)

    # The quickjs realm it needs, its `realm` line's ("shared" or
    # "isolated"), or nil when it runs in either.
    def realm = Scenarios.realm(directory.join('steps.txt'))
  end

  module_function

  # Every scenario under `root`: each directory with a steps.txt.
  def all(root = ROOT)
    Dir[Pathname.new(root).join('*/steps.txt').to_s].sort.map do |path|
      directory = Pathname.new(path).dirname
      Scenario.new(directory.basename.to_s, directory)
    end
  end

  # The steps of a steps.txt, as maps for scenario.run.
  def steps(path)
    steps = []
    File.readlines(path, chomp: true).each_with_index do |line, index|
      next if line.strip.empty? || line.lstrip.start_with?('#')

      where = "#{path}:#{index + 1}"
      next if line.start_with?('expect ', 'realm ')

      if line.start_with?(' ', "\t")
        raise Error, "#{where}: an indented line belongs to send-many" unless steps.last&.key?('sendMany')

        to, event, data = words(line.strip, 2)
        raise Error, "#{where}: needs <alias> <event>" unless event

        steps.last['sendMany'] << message({ 'to' => to, 'event' => event }, data, where)
        next
      end
      steps << step(line, where)
    end
    steps
  end

  # The outcome a steps.txt expects in `language` (the chart language of
  # the run): the line `expect <outcome> on <language>…` that names it,
  # else the line `expect <outcome>`, else pass. At most one line without
  # `on`, and a language on one line at most. The canaries
  # (outcome-fail, outcome-timeout, outcome-compile) expect the others, so
  # a runner or an adapter that answers pass for everything fails them.
  def expected(path, language = nil)
    lines = File.readlines(path, chomp: true).each_with_index.select { |line, _| line.start_with?('expect ') }
    outcomes = {}
    lines.each do |line, index|
      outcome, on, *languages = line.delete_prefix('expect ').split
      where = "#{path}:#{index + 1}"
      raise Error, "#{where}: expect #{OUTCOMES.join('|')} [on <language>…]" unless OUTCOMES.include?(outcome)
      raise Error, "#{where}: expect <outcome> on <language>…" if on && (on != 'on' || languages.empty?)

      (on ? languages : [nil]).each do |each|
        raise Error, "#{where}: one expect line at most#{each ? " for #{each}" : ''}" if outcomes.key?(each)

        outcomes[each] = outcome
      end
    end
    outcomes.fetch(language) { outcomes.fetch(nil, 'pass') }
  end

  REALMS = %w[shared isolated].freeze

  # The realm a steps.txt's line `realm <realm>` names, at most one, else nil.
  def realm(path)
    lines = File.readlines(path, chomp: true).each_with_index.select { |line, _| line.start_with?('realm ') }
    raise Error, "#{path}:#{lines[1].last + 1}: one realm line at most" if lines.size > 1
    return nil if lines.empty?

    line, index = lines.first
    realm = line.delete_prefix('realm ').strip
    raise Error, "#{path}:#{index + 1}: realm #{REALMS.join('|')}" unless REALMS.include?(realm)

    realm
  end

  def step(line, where)
    command, rest = line.split(' ', 2)
    case command
    when 'image'
      names = rest.to_s.split
      raise Error, "#{where}: image needs documents" if names.empty?

      { 'image' => names.map { |name| "#{name}.scxml" } }
    when 'spawn'
      name, chart, params = words(rest, 2)
      raise Error, "#{where}: needs spawn <alias> <chart>" unless chart

      step = { 'spawn' => name, 'chart' => chart }
      step['params'] = value(params, where) if params
      step
    when 'send'
      name, event, data = words(rest, 2)
      raise Error, "#{where}: needs send <alias> <event>" unless event

      message({ 'send' => name, 'event' => event }, data, where)
    when 'send-many' then { 'sendMany' => [] }
    when 'advance' then { 'advance' => Integer(rest.to_s.strip, exception: false) || raise(Error, "#{where}: advance <ms>") }
    when 'hibernate', 'snapshot', 'restore'
      raise Error, "#{where}: #{command} needs a name" unless rest&.match?(/\A\S+\z/)

      { command => rest }
    when 'migrate' then { 'migrate' => migration(rest.to_s.split, where) }
    else raise Error, "#{where}: unknown step #{command.inspect}"
    end
  end

  # The first `count` words, then the rest of the line (a value) or nil.
  def words(text, count)
    parts = text.to_s.strip.split(' ', count + 1)
    parts.fill(nil, parts.size...count + 1)
  end

  def message(step, data, where)
    step['data'] = value(data, where) if data
    step
  end

  def value(text, where)
    CBOR::Parser.new(text).parse
  rescue CBOR::Error => e
    raise Error, "#{where}: #{e.message}"
  end

  def migration(words, where)
    options = {}
    until words.empty?
      case words.shift
      when 'wake' then options['wake'] = true
      when 'timeout' then options['timeout'] = Integer(words.shift.to_s, exception: false) || raise(Error, "#{where}: timeout <ms>")
      else raise Error, "#{where}: migrate [wake] [timeout <ms>]"
      end
    end
    options
  end
end
