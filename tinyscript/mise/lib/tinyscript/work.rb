# frozen_string_literal: true

require 'open3'
require 'timeout'
require 'uri'
require_relative '../tinyscript'
require_relative 'workspace'

module Tinyscript
  # Outstanding work (work/*.xml): audits whose items each carry a measure, a
  # shell command that says whether the item is done. sxml reads and changes
  # the files; this runs the measures and prints the list.
  module Work
    DIR = Tinyscript::ROOT.join('work')
    SCHEMA = DIR.join('work.xsd')
    QUERY = DIR.join('work.xq')
    CLEAR = DIR.join('clear.xq')
    PRIORITIES = DIR.join('priorities.xml')
    SPEC = Tinyscript::ROOT.join('spec/tinyscript.xml')
    # A measure is a scan of the tree, not a build: one that runs longer is wrong.
    SECONDS = 120

    class Error < StandardError; end

    # An item, or a keep with a measure, and what its measure says now.
    Entry = Struct.new(:type, :audit, :id, :priority, :kind, :verdict, :effort, :after, :title, :compare, :target,
                       :baseline, :command, :refs, :cleared, :reason, :file, :value, :problem, keyword_init: true) do
      def item? = type == 'item'
      def cleared? = !cleared.empty?
      def met? = !value.nil? && (compare == 'at-most' ? value <= target : value >= target)
      # A cleared item the maintainer decided against (its measure was not met then) cannot regress.
      def decided? = cleared? && cleared.split[3] == 'false'

      def state
        return :broken if value.nil?
        return met? ? :kept : :lost unless item?
        return decided? || met? ? :cleared : :regressed if cleared?

        met? ? :ready : :open
      end

      def outstanding? = %i[open ready regressed broken lost].include?(state)
    end

    module_function

    def sxml = Tinyscript.sxml(Tinyscript::Workspace.find(Tinyscript::CHECKOUT))

    def files = DIR.glob('*.xml').reject { |path| [PRIORITIES, DIR.join(%q(modules.xml))].include?(path) }.sort

    def run_sxml(*arguments)
      output, errors, status = Open3.capture3(sxml, *arguments.map(&:to_s), chdir: Tinyscript::ROOT.to_s)
      raise Error, (errors.empty? ? output : errors).strip unless status.success?

      output
    end

    def query(action, **params)
      arguments = ['xquery', '--method=text', "--param=action=#{action}", "--param=files=#{files.join('|')}",
                   "--param=priorities=#{PRIORITIES}", "--param=spec=#{SPEC}"]
      params.each { |name, value| arguments << "--param=#{name}=#{value}" }
      run_sxml(*arguments, QUERY)
    end

    def fields(line) = line.split("\t", -1).map { |field| URI.decode_www_form_component(field) }

    # [[id, title], ...], most urgent first.
    def priorities = query('priorities').lines(chomp: true).map { |line| fields(line) }

    # Every item and measured keep, unmeasured.
    def entries
      query('records').lines(chomp: true).reject(&:empty?).map do |line|
        type, audit, id, priority, kind, verdict, effort, after, title, compare, target, baseline, command, refs, cleared, reason, file = fields(line)
        Entry.new(type:, audit:, id:, priority:, kind:, verdict:, effort:, after:, title:, compare:, target: Integer(target),
                  baseline: Integer(baseline), command:, refs: refs.split, cleared:, reason:, file: Pathname.new(file))
      end
    end

    # The integer on the last line the measure prints, or nil with what went wrong.
    def measure(entry)
      output, errors, = Timeout.timeout(SECONDS) do
        Open3.capture3({ 'LC_ALL' => 'C' }, 'sh', '-c', entry.command, chdir: Tinyscript::ROOT.to_s)
      end
      last = output.lines.map(&:strip).reject(&:empty?).last
      return Integer(last, 10) if last&.match?(/\A-?\d+\z/)

      entry.problem = "the measure printed no integer#{errors.strip.empty? ? '' : ": #{errors.strip.lines.last.strip}"}"
      nil
    rescue Timeout::Error
      entry.problem = "the measure ran past #{SECONDS} seconds"
      nil
    end

    # `list` with each entry's value measured, a few at a time.
    def measured(list)
      queue = Queue.new
      list.each { |entry| queue << entry }
      Array.new([Tinyscript.jobs, 1].max) do
        Thread.new do
          loop do
            entry = queue.pop(true)
            entry.value = measure(entry)
          rescue ThreadError
            break
          end
        end
      end.each(&:join)
      list
    end

    # What is wrong with the files themselves: the schema, references between
    # them and the plan, evidence that names a file or a line that is gone.
    def problems
      found = files.push(PRIORITIES).flat_map do |path|
        output, errors, status = Open3.capture3(sxml, 'validate', "--schema=#{SCHEMA}", path.to_s)
        status.success? ? [] : (output + errors).lines(chomp: true).reject(&:empty?)
      end
      return found unless found.empty?

      found = query('check').lines(chomp: true).reject(&:empty?)
      entries.each do |entry|
        entry.refs.each do |ref|
          path, lines = ref.split(':')
          file = Tinyscript::ROOT.join(path)
          if !file.exist?
            found << "#{entry.id}: its evidence names #{path}, which is gone"
          elsif lines && file.file? && lines.split('-').last.to_i > file.each_line.count
            found << "#{entry.id}: its evidence names #{ref}, past the file's end"
          end
        end
      end
      found
    end

    def commit
      output, = Open3.capture2('git', 'rev-parse', '--short=12', 'HEAD', chdir: Tinyscript::ROOT.to_s)
      output.strip
    end

    def progress(entry)
      return '?' if entry.value.nil?

      moved = entry.value == entry.baseline ? '' : " (#{entry.baseline} when written)"
      "#{entry.value} #{entry.compare == 'at-most' ? '<=' : '>='} #{entry.target}#{moved}"
    end

    MARK = { open: ' ', ready: '+', regressed: '!', broken: '?', lost: '!', cleared: 'x', kept: ' ' }.freeze

    def line(entry)
      note = { ready: 'met: clear it', regressed: 'REGRESSED', broken: entry.problem, lost: 'LOST' }[entry.state]
      format('  %<mark>s %<id>-34s %<progress>-28s %<title>s%<note>s', mark: MARK.fetch(entry.state), id: entry.id,
             progress: progress(entry), title: entry.title, note: note ? "  [#{note}]" : '')
    end

    # The list: outstanding items by priority, then what a keep's measure says is lost.
    def list(all: false, priority: nil, audit: nil)
      everything = measured(entries)
      chosen = everything.select { |entry| (priority.nil? || entry.priority == priority) && (audit.nil? || entry.audit == audit) }
      items = chosen.select(&:item?)
      shown = all ? items : items.select(&:outstanding?)
      count = ->(state) { items.count { |entry| entry.state == state } }
      out = ["tinyscript at #{commit}: #{items.count(&:outstanding?)} outstanding of #{items.size} items " \
             "(#{count.call(:ready)} met and ready to clear, #{count.call(:regressed)} regressed), #{count.call(:cleared)} cleared"]
      priorities.each do |id, title|
        group = shown.select { |entry| entry.priority == id }
        next if group.empty?

        out << '' << "#{id}: #{title} (#{group.count(&:outstanding?)} outstanding)"
        group.sort_by { |entry| [entry.state == :regressed ? 0 : 1, entry.audit] }.each { |entry| out << line(entry) }
      end
      keeps = chosen.reject(&:item?)
      lost = keeps.select(&:outstanding?)
      out << '' << "keep: #{keeps.size - lost.size} of #{keeps.size} measured properties hold" unless keeps.empty?
      (all ? keeps : lost).each { |entry| out << line(entry) }
      out << '' << 'mise run work --show ID prints an item; --clear ID clears one whose measure is met; --all lists cleared items too.'
      [out.join("\n"), items.none? { |entry| entry.state == :regressed } && lost.empty?]
    end

    def show(id)
      entry = entries.find { |candidate| candidate.id == id } or raise Error, "no item or keep #{id}"
      measured([entry])
      "#{query('show', id: id)}\n\nNow: #{progress(entry)} (#{entry.state})#{entry.problem ? ": #{entry.problem}" : ''}\n"
    end

    # Clears `id`: its measure must be met, or `reason` says why the item goes unmet.
    def clear(id, reason: nil)
      entry = entries.find { |candidate| candidate.id == id && candidate.item? } or raise Error, "no item #{id}"
      measured([entry])
      raise Error, "#{id}: #{entry.problem}" if entry.value.nil?
      unless entry.met? || reason
        raise Error, "#{id} is not done: its measure gives #{progress(entry)}. Do the work, or clear it with --reason TEXT " \
                     'when the maintainer decided against it.'
      end
      text = run_sxml('xquery', "--context-item=#{entry.file}", "--param=id=#{id}", "--param=date=#{Time.now.strftime('%Y-%m-%d')}",
                      "--param=commit=#{commit}", "--param=value=#{entry.value}", "--param=met=#{entry.met?}",
                      "--param=reason=#{entry.met? ? '' : reason}", CLEAR)
      entry.file.binwrite(text.end_with?("\n") ? text : "#{text}\n")
      "#{id} cleared at #{commit}, measuring #{progress(entry)}#{entry.met? ? '' : " (unmet: #{reason})"}\n"
    end
  end
end
