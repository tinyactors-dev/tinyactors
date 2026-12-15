# frozen_string_literal: true

require_relative 'work'

module Tinyscript
  # The module graph: work/modules.xml says which module each file of src/ is in
  # and which modules it may call; this reads the calls the code makes and marks
  # the ones the graph does not allow. A call is a use, in one file, of a function
  # another file defines at file scope without `static`; functions defined in
  # headers belong to no module and are not counted.
  module Modules
    FILE = Work::DIR.join('modules.xml')
    QUERY = Work::DIR.join('modules.xq')
    DEFINITION = /^(?!static)[A-Za-z_][^\n;{}()]*?\b(ta_[a-z0-9_]+)\s*\([^;{}]*\)\s*\n?\{/m
    CALL = /\b(ta_[a-z0-9_]+)\s*\(/

    Module = Struct.new(:id, :patterns, :uses, :role, :files, :lines)
    Abstraction = Struct.new(:id, :priority, :items, :removes, :title, :what)
    Graph = Struct.new(:modules, :abstractions, :calls, :problems) do
      # calls: {[from, to] => {symbol => count}}
      def allowed?(from, to) = modules.find { |m| m.id == from }.uses.include?(to)
      def edges = calls.keys.sort
      def violations = edges.reject { |from, to| allowed?(from, to) }
      def count(edge) = calls.fetch(edge, {}).values.sum
    end

    module_function

    def graph
      Work.run_sxml('validate', "--schema=#{Work::SCHEMA}", FILE)
      lines = Work.run_sxml('xquery', '--method=text', "--context-item=#{FILE}", "--param=priorities=#{Work::PRIORITIES}", QUERY)
                  .lines(chomp: true).map { |line| Work.fields(line) }
      problems = lines.select { |fields| fields[0] == 'problem' }.map { |fields| fields[1] }
      modules = lines.select { |fields| fields[0] == 'module' }.map { |_, id, files, uses, role| Module.new(id, files.split, uses.split, role, [], 0) }
      abstractions = lines.select { |fields| fields[0] == 'abstraction' }.map do |_, id, priority, items, removes, title, what|
        Abstraction.new(id, priority, items.split, removes.split.map { |edge| edge.split('>') }, title, what)
      end
      texts = Tinyscript::ROOT.glob('src/*.c').sort.to_h { |path| [path.basename('.c').to_s, path.binread] }
      owner = {}
      texts.each do |name, text|
        homes = modules.select { |m| m.patterns.any? { |pattern| File.fnmatch(pattern, name) } }
        problems << "src/#{name}.c is in #{homes.empty? ? 'no module' : homes.map(&:id).join(' and ')}" unless homes.size == 1
        next if homes.empty?

        owner[name] = homes.first.id
        homes.first.files << name
        homes.first.lines += text.count("\n")
      end
      defined = {}
      texts.each { |name, text| text.scan(DEFINITION) { defined[Regexp.last_match(1)] ||= owner[name] } }
      calls = Hash.new { |hash, key| hash[key] = Hash.new(0) }
      texts.each do |name, text|
        from = owner[name] or next
        text.scan(CALL) do
          to = defined[Regexp.last_match(1)]
          calls[[from, to]][Regexp.last_match(1)] += 1 if to && to != from
        end
      end
      Graph.new(modules, abstractions, calls, problems)
    end

    def edge(text)
      from, to = text.split('>')
      [from, to]
    end

    def top(symbols, limit) = symbols.sort_by { |symbol, count| [-count, symbol] }.first(limit).map { |symbol, count| "#{symbol} #{count}" }.join(', ')

    def report(graph)
      out = ["modules, lowest first (lines of src/*.c; may call):"]
      graph.modules.each { |m| out << format('  %-9s %6d  %s', m.id, m.lines, m.uses.empty? ? '-' : m.uses.join(' ')) }
      out << '' << 'calls the graph allows (call sites/functions):'
      graph.edges.select { |from, to| graph.allowed?(from, to) }.each { |from, to| out << format('  %-9s > %-9s %5d/%d', from, to, graph.count([from, to]), graph.calls[[from, to]].size) }
      out << '' << 'calls it does not allow:'
      graph.violations.each do |from, to|
        why = graph.abstractions.select { |a| a.removes.include?([from, to]) }.map(&:id)
        out << format('  %-9s > %-9s %5d/%-4d %s', from, to, graph.count([from, to]), graph.calls[[from, to]].size, why.empty? ? '(no abstraction named)' : why.join(' '))
        out << "      #{top(graph.calls[[from, to]], 4)}"
      end
      out << '' << 'missing abstractions (call sites each removes):'
      graph.abstractions.each do |a|
        sites = a.removes.sum { |e| graph.allowed?(*e) ? 0 : graph.count(e) }
        out << format('  %-22s %5d  %s%s', a.id, sites, a.title, a.items.empty? ? '' : " (#{a.items.join(', ')})")
      end
      total = graph.violations.sum { |e| graph.count(e) }
      out << '' << "#{total} call sites on #{graph.violations.size} edges are outside the graph; #{graph.edges.size - graph.violations.size} edges are inside it."
      out.join("\n")
    end
  end
end
