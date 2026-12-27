# frozen_string_literal: true

require 'json'
require 'open3'
require 'tmpdir'
require 'fileutils'
require 'etc'
require 'pathname'

module Tinyscript
  # The command-line cases of tests/cases/ (spec/cases.xsd, d-cli-cases): sxml validates
  # each file and turns it into JSON (spec/cases.xq); each case runs in a scratch
  # directory of its own, its failures reported by its id with what was expected and
  # what came; a failing case does not stop the others.
  class Cases
    ROOT = Pathname.new(__dir__).join("../../..").expand_path
    PROJECT_ENTRIES = %w[tests examples bench corpus].freeze

    Failure = Struct.new(:case_id, :file, :messages, :known, keyword_init: true)

    def initialize(binary:, sxml:, files:, only: nil, jobs: Etc.nprocessors, verbose: false)
      @binary = File.expand_path(binary)
      @sxml = sxml
      @files = files
      @only = only
      abort "cases: --jobs must be at least 1, not #{jobs}" unless jobs.is_a?(Integer) && jobs.positive?
      @jobs = jobs
      @verbose = verbose
    end

    def run
      cases = load
      cases.select! { |c| @only.include?(c['id']) } if @only
      abort "no case named #{@only.join(', ')}" if @only && cases.empty?
      results = Array.new(cases.length)
      queue = Queue.new
      cases.each_with_index { |c, i| queue << [c, i] }
      @jobs.times.map do
        Thread.new do
          loop do
            c, i = begin
              queue.pop(true)
            rescue ThreadError
              break
            end
            results[i] = [c, run_case(c)]
          end
        end
      end.each(&:join)
      report(results)
    end

    private

    def load
      schema = ROOT.join('spec/cases.xsd').to_s
      out, status = Open3.capture2e(@sxml, 'validate', "--schema=#{schema}", *@files)
      abort "tests/cases: not valid against spec/cases.xsd\n#{out}" unless status.success?
      query = ROOT.join('spec/cases.xq').to_s
      cases = @files.flat_map do |file|
        json, err, status = Open3.capture3(@sxml, 'xquery', '--method=json', "--context-item=#{file}", query)
        abort "#{file}: #{err}" unless status.success?
        JSON.parse(json).each { |c| c['file'] = file }
      end
      ids = cases.group_by { |c| c['id'] }.select { |_, v| v.length > 1 }.keys
      abort "case ids used twice: #{ids.join(', ')}" unless ids.empty?
      cases
    end

    def report(results)
      failed = results.reject { |_, messages| messages.empty? }
      known = failed.select { |c, _| c['fails'] }
      fixed = results.select { |c, messages| c['fails'] && messages.empty? }
      unexpected = failed.reject { |c, _| c['fails'] }
      known.each do |c, messages|
        puts "known failure #{c['id']} (#{c['fails']})"
        messages.each { |m| puts indent(m) } if @verbose
      end
      fixed.each { |c, _| puts "FIXED #{c['id']} (#{File.basename(c['file'])}): it passes now; remove its fails=" }
      unexpected.each do |c, messages|
        puts "FAIL #{c['id']} (#{File.basename(c['file'])}): #{c['description']}"
        messages.each { |m| puts indent(m) }
      end
      puts "cases: #{results.length} run, #{results.length - failed.length} passed, " \
           "#{known.length} known failures, #{unexpected.length} failed, #{fixed.length} fixed"
      unexpected.empty? && fixed.empty?
    end

    def indent(text) = text.gsub(/^/, '    ')

    def run_case(c)
      messages = []
      Dir.mktmpdir('tinyscript-case-') do |scratch|
        PROJECT_ENTRIES.each { |e| File.symlink(ROOT.join(e).to_s, File.join(scratch, e)) }
        c['steps'].each do |step|
          case step['kind']
          when 'file' then write(scratch, step, 'wb')
          when 'append' then write(scratch, step, 'ab')
          when 'files' then write_files(scratch, step)
          when 'command' then messages.concat(command(scratch, step))
          when 'same' then messages.concat(same(scratch, step))
          end
        end
      end
      messages
    rescue StandardError => e
      ["the runner failed: #{e.class}: #{e.message}"]
    end

    def write(scratch, step, mode)
      path = File.join(scratch, step['name'])
      FileUtils.mkdir_p(File.dirname(path))
      bytes = if step['from']
                File.binread(ROOT.join(step['from']))
              elsif step['encoding'] == 'hex'
                [expand(step['parts']).gsub(/\s+/, '')].pack('H*')
              else
                text = trim(expand(step['parts']))
                text.end_with?("\n") ? text : "#{text}\n"
              end
      File.open(path, mode) { |f| f.write(bytes) }
    end

    # <files>: count files, {i} in the name and <i/> in the text each one's number.
    def write_files(scratch, step)
      from = Integer(step.fetch('from', '0'))
      (from...(from + Integer(step['count']))).each do |i|
        path = File.join(scratch, step['name'].gsub('{i}', i.to_s))
        FileUtils.mkdir_p(File.dirname(path))
        text = trim(expand(step['parts'], i))
        File.binwrite(path, text.end_with?("\n") ? text : "#{text}\n")
      end
    end

    def expand(parts, index = nil)
      parts.map do |part|
        if part['text'] then part['text']
        elsif (r = part['repeat'])
          (r['from']...(r['from'] + r['count'])).map { |i| expand(r['parts'], i) }.join
        elsif (x = part['index'])
          value = x['mod'].positive? ? index % x['mod'] : index
          (value + x['plus']).to_s
        end
      end.join
    end

    # One newline after the start tag and the indentation before the end tag are layout.
    def trim(text)
      text = text.delete_prefix("\n")
      text.sub(/\n[ \t]*\z/, "\n")
    end

    # stdin: the command's standard input (a <stdin>, laid out as a file's text), empty without one.
    def execute(scratch, argv, stdin = nil)
      stdout, stderr, status = Open3.capture3(@binary, *argv, chdir: scratch, binmode: true,
                                              stdin_data: stdin ? trim(stdin) : '')
      { stdout: stdout, stderr: stderr, status: status }
    end

    def command(scratch, step)
      result = execute(scratch, step['argv'], step['stdin'])
      shown = "tinyscript #{step['argv'].join(' ')}"
      messages = []
      expectations = step['expect']
      unless any_exit?(expectations)
        expectations = expectations + [{ 'kind' => 'exit', 'text' => 'success' }]
      end
      expectations.each do |e|
        problem = check(scratch, result, e)
        messages << "#{shown}: #{problem}" if problem
      end
      unless messages.empty?
        messages << "  exit status #{result[:status].exitstatus}" \
                    "\n  stdout: #{excerpt(result[:stdout])}\n  stderr: #{excerpt(result[:stderr])}"
      end
      messages
    end

    def any_exit?(expectations)
      expectations.any? do |e|
        e['kind'] == 'exit' || (e['kind'] == 'one-of' && e['groups'].any? { |g| any_exit?(g) })
      end
    end

    def excerpt(text)
      text = text.dup.force_encoding('UTF-8').scrub
      text = "#{text[0, 2000]}..." if text.length > 2000
      text.inspect
    end

    def stream(scratch, result, e)
      if e['file']
        File.binread(File.join(scratch, e['file']))
      else
        case e['stream'] || 'stdout'
        when 'stdout' then result[:stdout]
        when 'stderr' then result[:stderr]
        when 'output' then result[:stdout] + result[:stderr]
        end
      end.dup.force_encoding('UTF-8')
    end

    def check(scratch, result, e)
      case e['kind']
      when 'exit' then check_exit(result[:status], e['text'])
      when 'stdout', 'stderr', 'output'
        actual = e['kind'] == 'output' ? result[:stdout] + result[:stderr] : result[e['kind'].to_sym]
        expected = e['file'] ? File.binread(File.join(scratch, e['file'])) : trim(e['text'])
        compare(e['kind'], actual.dup.force_encoding('UTF-8'), expected.dup.force_encoding('UTF-8'), e['exact'] == 'true')
      when 'contains', 'matches' then search(stream(scratch, result, e), e)
      when 'calls' then calls(result[:stdout].dup.force_encoding('UTF-8'), e)
      when 'one-of'
        problems = e['groups'].map do |group|
          group = group + [{ 'kind' => 'exit', 'text' => 'success' }] unless any_exit?(group)
          group.filter_map { |x| check(scratch, result, x) }
        end
        return nil if problems.any?(&:empty?)

        "none of the alternatives holds: #{problems.map { |p| p.join('; ') }.join(' | ')}"
      end
    end

    def check_exit(status, want)
      code = status.exitstatus
      ok = case want
           when 'success' then code&.zero?
           when 'failure' then code && !code.zero?
           when 'any' then true
           else code == Integer(want)
           end
      ok ? nil : "expected exit #{want}, got #{code.inspect}#{" (signal #{status.termsig})" if status.signaled?}"
    end

    def compare(what, actual, expected, exact)
      unless exact
        actual = actual.sub(/\n+\z/, '')
        expected = expected.sub(/\n+\z/, '')
      end
      return nil if actual == expected

      "#{what} differs\n  expected: #{excerpt(expected)}\n  actual:   #{excerpt(actual)}"
    end

    def function_body(text, name)
      lines = []
      inside = false
      text.each_line do |line|
        if line.start_with?('func ')
          inside = line.split[2] == name
          next
        end
        lines << line if inside
      end
      lines.join
    end

    def search(text, e)
      text = function_body(text, e['function']) if e['function']
      what = e['kind'] == 'matches' ? "/#{e['pattern']}/" : e['text'].inspect
      test = if e['kind'] == 'matches'
               pattern = Regexp.new(e['pattern'])
               ->(s) { pattern.match?(s) }
             elsif e['line'] == 'true'
               ->(s) { s == e['text'] }
             else
               ->(s) { s.include?(e['text']) }
             end
      if e['count']
        n = text.each_line.count { |l| test.call(l.chomp) }
        return n == Integer(e['count']) ? nil : "expected #{e['count']} lines with #{what}, found #{n}"
      end
      found = if e['line'] == 'true'
                text.each_line.any? { |l| test.call(l.chomp) }
              else
                test.call(text)
              end
      where = e['file'] || e['stream'] || 'stdout'
      where += " in #{e['function']}" if e['function']
      if e['absent'] == 'true'
        found ? "#{where} has #{what}, which it must not" : nil
      else
        found ? nil : "#{where} lacks #{what}"
      end
    end

    # The calls of a disassembly: per function, each call to `to` with the last
    # i32.const before it and whether that constant was the line right before it.
    def calls(text, e)
      ids = {}
      text.each_line { |l| f = l.split; ids[f[2]] ||= f[1] if f[0] == 'func' }
      target = ids[e['to']]
      found = []
      function = nil
      slot = nil
      previous = nil
      text.each_line do |line|
        f = line.split
        if f[0] == 'func'
          function = f[2]
        elsif f[1] == 'call' && target && f[2] == target && (e['in'].nil? || e['in'] == function)
          found << { function: function, slot: slot, right_after: previous }
        end
        slot = f[2] if f[1] == 'i32.const'
        previous = f[1] == 'i32.const' ? f[2] : nil
      end
      where = "calls#{" in #{e['in']}" if e['in']} to #{e['to']}"
      return "#{where}: expected #{e['count']}, found #{found.length}" if e['count'] && found.length != Integer(e['count'])
      return "#{where}: expected at least #{e['min']}, found #{found.length}" if e['min'] && found.length < Integer(e['min'])
      if e['slots'] && found.map { |x| x[:slot] }.join(',') != e['slots']
        return "#{where}: expected slots #{e['slots']}, found #{found.map { |x| x[:slot] }.join(',')}"
      end
      if e['after'] && found.none? { |x| x[:right_after] == e['after'] }
        return "#{where}: none right after i32.const #{e['after']}"
      end

      nil
    end

    def same(scratch, step)
      first, second = step.values_at('first', 'second').map do |program|
        case step['what']
        when 'code', 'functions'
          r = execute(scratch, ['disassemble', program])
          return ["disassemble #{program} failed: #{r[:stderr]}"] unless r[:status].success?

          step['what'] == 'code' ? r[:stdout] : r[:stdout].lines.grep(/^func/).join
        else
          execute(scratch, ['run', program])[:stdout]
        end
      end
      return [] if first == second

      ["#{step['first']} and #{step['second']} differ in #{step['what']}:\n" \
       "  #{step['first']}: #{excerpt(first)}\n  #{step['second']}: #{excerpt(second)}"]
    end
  end
end
