# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'json'
require 'open3'
require 'pathname'
require_relative 'images'
require_relative 'test262'

module Tinyscript
  # The census of refusals (mise run refusals): every program the suites
  # compile, grouped by what stops it. The compiler reports the first
  # construct it cannot lower ("not lowered yet: X"), so each program has
  # one blocker per unit it compiles, and lowering X moves the programs it
  # blocks on, to a pass or to their next refusal.
  #
  # The suites:
  # - t262: test262 as `mise run t262` runs it (test262/run.sh: a Script,
  #   strict, the harness prepended), compiled and run; every Nth test with
  #   --run-sample N, since a run costs a dozen processes;
  # - probe: every test262 test again, compiled only, with the parts apart
  #   so that one refusal does not hide the others: the test's own code as
  #   the body of a function in a module (strict, as the run is; a test
  #   with the module flag as the module it is), and each harness file it
  #   includes the same way, once. A probe's blockers are its body's first
  #   refusal and those of its harness files: it sees past a refusal of the
  #   script's top level, which a run cannot. Negative tests are left out
  #   (a refusal is their pass), and so are the tests run.sh skips;
  # - transcripts: every transcript (tests/transcripts/, failing/,
  #   corpus/transcripts/, corpus/shims/), compiled and replayed;
  # - cli: tests/*.js, tests/*.ts, bench/*.js and the tests/ directories
  #   with an index, compiled by the CLI (not run: benchmarks run long);
  # - scxml: the SCXML fixtures and the W3C charts, through the datamodel.
  #
  # A group is a status and a message with positions taken out. Its count
  # is the programs it blocks; "only" the programs it blocks alone, which
  # pass (compile, for the probe) once it goes, as far as first refusals
  # show.
  class Refusals
    # A program's outcome: no blockers for a pass, else each blocker [key, where].
    Outcome = Struct.new(:suite, :program, :blockers, keyword_init: true)
    SUITES = %w[t262 probe transcripts cli scxml].freeze

    # The group of a diagnostic's text: [status, message]. The CLI writes
    # "syntax error: " for INVALID and "outside the supported profile: " for
    # UNSUPPORTED; the image dump writes the status's name.
    def self.classify(text)
      text = text.to_s.strip
      if (match = text.match(/\A(INVALID|UNSUPPORTED|LIMIT|status) source \d+ offset \d+:\s*(.*)\z/m))
        return [match[1], match[2].lines.first.to_s.strip]
      end
      return ['INVALID', text.delete_prefix('syntax error: ')] if text.start_with?('syntax error: ')
      return ['UNSUPPORTED', text.delete_prefix('outside the supported profile: ')] if text.start_with?('outside the supported profile: ')

      ['LIMIT', text]
    end

    # The family that owns a group, by the construct its message names.
    FAMILIES = [
      ['parse', ->(status, message) { status == 'INVALID' || message.match?(/\Aunexpected token|\Aexpected (an? |identifier)/) }],
      ['classes', /class|private|super|field_definition|method_definition|static_block|accessor|brand/],
      ['shapes', /shape|layout|annotat|type_annotation|interface|hint/],
      ['patterns', /pattern|destructur|visitor|rest_element|assignment_pattern/],
      ['functions', /generator|async|await|yield|arrow|function|parameter|arguments|new\.target|\bthis\b|meta_property|entry point/],
      ['frame', /global|new_expression|\bnew\b|module|import|export|initializer|member assignment|session variable|first-class/],
      ['statements', /statement|switch|catch|finally|label|break|continue|for_|while|\bdo\b|\bif\b|declaration|clause|block/],
      ['expressions', /./]
    ].freeze

    def self.family(status, message)
      return 'runtime' if status == 'runtime'
      return 'limit' if status == 'LIMIT'

      FAMILIES.find { |_name, test| test.is_a?(Regexp) ? test.match?(message) : test.call(status, message) }&.first || 'expressions'
    end

    def initialize(workspace, build:, jobs:, suites:, t262:, sample:, run_sample:)
      @workspace = workspace
      @root = workspace.directory.join('tinyscript')
      @build = build
      @jobs = jobs
      @suites = suites
      @t262 = t262
      @sample = sample
      @run_sample = run_sample
      @out = @root.join(build)
      @outcomes = []
    end

    attr_reader :outcomes

    def run
      started = Time.now
      @compiler = Images.new(@workspace.directory, build: @build, workspace: @workspace, out: @out.join('images')).build
      @timings = { 'build' => Time.now - started }
      timed('test262 run') { test262 } if @suites.include?('t262')
      timed('test262 probe') { probe } if @suites.include?('probe')
      timed('programs') { programs } if (@suites & %w[transcripts cli scxml]).any?
      self
    end

    # { key => { count:, only:, suites: {suite => n}, examples: [[suite, program, where]] } }, most frequent first.
    def groups
      table = Hash.new { |hash, key| hash[key] = { count: 0, only: 0, examples: [], suites: Hash.new(0) } }
      @outcomes.each do |outcome|
        keys = outcome.blockers.map(&:first).uniq
        outcome.blockers.uniq(&:first).each do |key, where|
          entry = table[key]
          entry[:count] += 1
          entry[:only] += 1 if keys.size == 1
          entry[:suites][outcome.suite] += 1
          entry[:examples] << [outcome.suite, outcome.program, where] if entry[:examples].count { |example| example[0] == outcome.suite } < 3
        end
      end
      table.sort_by { |key, entry| [-entry[:count], key] }.to_h
    end

    def totals
      @outcomes.group_by(&:suite).transform_values do |list|
        { programs: list.size, pass: list.count { |outcome| outcome.blockers.empty? } }
      end
    end

    def report(top:)
      lines = ['programs:']
      totals.each do |suite, total|
        lines << format('  %-12s %6d, %6d pass', suite, total[:programs], total[:pass])
      end
      lines << ''
      present = SUITES & totals.keys
      lines << format('%6s %6s  %s  %-11s  %s', 'count', 'only', present.map { |suite| format('%6s', suite[0, 6]) }.join(' '), 'family', 'refusal')
      groups.first(top).each do |key, entry|
        status, message = JSON.parse(key)
        columns = present.map { |suite| format('%6d', entry[:suites][suite]) }.join(' ')
        lines << format('%6d %6d  %s  %-11s  %s: %s', entry[:count], entry[:only], columns, self.class.family(status, message), status, message)
        entry[:examples].group_by(&:first).values.flat_map { |list| list.first(2) }.first(4).each { |suite, program, where| lines << "          #{suite} #{program}#{where ? " (#{where})" : ''}" }
      end
      lines << ''
      lines << "times: #{@timings.map { |name, seconds| "#{name} #{seconds.round} s" }.join(', ')}"
      lines.join("\n")
    end

    def write_json(path, commit:)
      document = {
        commit: commit, made: Time.now.utc.iso8601, sample: @sample, run_sample: @run_sample, totals: totals, timings: @timings.transform_values(&:round),
        groups: groups.map do |key, entry|
          status, message = JSON.parse(key)
          { status: status, message: message, family: self.class.family(status, message), count: entry[:count], only: entry[:only],
            suites: entry[:suites], examples: entry[:examples].map { |suite, program, where| { suite: suite, program: program, where: where } } }
        end
      }
      File.write(path, JSON.pretty_generate(document))
    end

    private

    def timed(name)
      started = Time.now
      yield
      @timings[name] = Time.now - started
    end

    def record(suite, program, status, message, where)
      blockers = status ? [[key(status, message), where]] : []
      @outcomes << Outcome.new(suite: suite, program: program, blockers: blockers)
    end

    def key(status, message) = JSON.generate([status, message.to_s.gsub(/\s+/, ' ').strip[0, 160]])

    def checkout
      @checkout ||= Test262.checkout(@workspace.repository, root: @root, sxml: Tinyscript.sxml(@workspace))
    end

    def t262_tests
      @t262_tests ||= Test262.tests(checkout, paths: @t262.empty? ? Test262::DIRECTORIES : @t262)
    end

    # test262 through run-one.sh, as mise run t262 runs it, every Nth test with a sample.
    def test262
      tests = t262_tests
      tests = tests.each_slice(@run_sample).map(&:first) if @run_sample > 1
      FileUtils.mkdir_p(@out.join('test262'))
      rows = Test262.run(tests, root: @root, checkout: checkout, tinyscript: @compiler.cli, results: @out.join('test262/results.tsv'),
                                jobs: @jobs)
      rows.each do |test, outcome, reason, _features, detail|
        next if outcome == 'skip'

        if outcome == 'pass'
          record('t262', test, nil, nil, nil)
          next
        end
        where = nil
        if (match = detail.to_s.match(/\A([^ :]+:\d+): (.*)\z/))
          where = match[1]
          detail = match[2]
        end
        case reason
        when 'compile-error', 'unsupported'
          status, message = self.class.classify(detail)
          record('t262', test, status, message, where)
        when 'timeout' then record('t262', test, 'runtime', 'timeout', where)
        when 'wrong-output' then record('t262', test, 'runtime', "wrong output: #{detail.to_s.sub(/\Aexpected a .*/, 'expected an error')[0, 60]}", where)
        else record('t262', test, 'runtime', runtime_message(detail), where)
        end
      end
    end

    # A test's frontmatter, as test262/frontmatter.awk reads it: { flags:, includes:, features:, negative: }.
    def self.frontmatter(text)
      block = text[%r{/\*---(.*?)---\*/}m, 1].to_s
      values = Hash.new { |hash, key| hash[key] = [] }
      key = nil
      block.each_line(chomp: true) do |line|
        if (match = line.match(/\A([A-Za-z_]+):(.*)\z/))
          key = match[1]
          values[key].concat(match[2].sub(/#.*/, '').scan(/[A-Za-z0-9_.$\/-]+/)) if %w[flags includes features].include?(key)
          values['negative'] << 'yes' if key == 'negative'
        elsif %w[flags includes features].include?(key) && (match = line.match(/\A *- *(.*)\z/))
          values[key].concat(match[1].scan(/[A-Za-z0-9_.$\/-]+/))
        elsif line.match?(/\A\S/)
          key = nil
        end
      end
      { flags: values['flags'], includes: values['includes'], features: values['features'], negative: !values['negative'].empty? }
    end

    # The probe: each test's own code and each harness file it includes, compiled apart.
    def probe
      tests = t262_tests
      tests = tests.each_slice(@sample).map(&:first) if @sample > 1
      scratch = @out.join('probe')
      FileUtils.rm_rf(scratch)
      FileUtils.mkdir_p(scratch)
      harness = {}
      lock = Mutex.new
      queue = Queue.new
      tests.each { |test| queue << test }
      skips = Test262.skips(@root, sxml: Tinyscript.sxml(@workspace))
      results = Queue.new
      Array.new(@jobs) do |worker|
        Thread.new do
          file = scratch.join("worker-#{worker}.js")
          image = scratch.join("worker-#{worker}.wasm")
          while (test = begin
            queue.pop(true)
          rescue ThreadError
            nil
          end)
            source = checkout.join('test', test)
            text = File.read(source, encoding: 'UTF-8')
            front = self.class.frontmatter(text)
            next if front[:negative] || Test262.skip(skips, test, front)

            names = %w[assert.js sta.js]
            names << 'doneprintHandle.js' if front[:flags].include?('async')
            names.concat(front[:includes])
            blockers = names.uniq.filter_map do |name|
              known = lock.synchronize { harness[name] ||= probe_harness(name, scratch.join('harness.js'), scratch.join('harness.wasm')) }
              known == :pass ? nil : known
            end
            own = if front[:flags].include?('module')
                    probe_compile(source, image, offset: 0)
                  else
                    File.write(file, "function census() {\n#{text}\n}\n")
                    probe_compile(file, image, offset: 1)
                  end
            blockers.unshift(own) if own
            results << Outcome.new(suite: 'probe', program: test, blockers: blockers)
            warn "refusals: probed #{results.size} of #{tests.size}" if (results.size % 5000).zero?
          end
        end
      end.each(&:join)
      @outcomes << results.pop until results.empty?
    end

    # A harness file's blocker [key, where], or :pass.
    def probe_harness(name, file, image)
      File.write(file, "function census() {\n#{File.read(checkout.join('harness', name), encoding: 'UTF-8')}\n}\n")
      blocker = probe_compile(file, image, offset: 1)
      blocker ? [blocker.first, "harness #{name}#{blocker.last ? ":#{blocker.last}" : ''}"] : :pass
    end

    # Compiles a module with the CLI into image: nil, or its blocker [key, "line:column"] (lines less offset).
    def probe_compile(path, image, offset:)
      FileUtils.rm_f(image)
      output, = @compiler.run([@compiler.cli.to_s, 'compile', '--out', image.to_s, path.to_s], {}, timeout: 60)
      return nil if File.file?(image)

      line = output.lines.first.to_s.sub(/\Atinyscript: /, '').strip
      where = nil
      if (match = line.match(/\A\S+?:(\d+):(\d+): (.*)\z/))
        where = "#{match[1].to_i - offset}:#{match[2]}"
        line = match[3]
      end
      [key(*self.class.classify(line)), where]
    end

    # A run-time failure's group: its first line, numbers and quoted text taken out.
    def runtime_message(detail)
      detail.to_s.sub(/\Atinyscript: /, '').gsub(/'[^']*'|"[^"]*"/, '…').gsub(/\d+/, 'N')[0, 100]
    end

    # The transcripts, the CLI's programs and the SCXML charts.
    def programs
      data = @out.join('replay-data')
      FileUtils.mkdir_p(data)
      inputs = Images.inputs(@workspace, data: data)
      wanted = { replay: 'transcripts', cli: 'cli', scxml: 'scxml' }
      inputs = inputs.select { |input| @suites.include?(wanted.fetch(input.kind)) }
      replay_data(inputs.select { |input| input.kind == :replay })
      dumps = @out.join('images')
      FileUtils.rm_rf(dumps)
      queue = Queue.new
      inputs.each { |input| queue << input }
      results = Queue.new
      Array.new(@jobs) do
        Thread.new do
          while (input = begin
            queue.pop(true)
          rescue ThreadError
            nil
          end)
            results << [input, run_input(input, dumps)]
          end
        end
      end.each(&:join)
      until results.empty?
        input, outcome = results.pop
        suite = wanted.fetch(input.kind)
        status, message, where = outcome
        record(suite, input.key, status, message, where)
      end
    end

    # The replay data of each transcript, made again only when the transcript or compile.xq changed.
    def replay_data(inputs)
      compiler = @root.join('tests/transcripts/compile.xq')
      salt = Digest::SHA256.file(compiler).hexdigest
      queue = Queue.new
      inputs.each { |input| queue << input }
      Array.new(@jobs) do
        Thread.new do
          while (input = begin
            queue.pop(true)
          rescue ThreadError
            nil
          end)
            target = input.arguments.first
            stamp = "#{target}.sha256"
            digest = Digest::SHA256.hexdigest(salt + File.binread(input.source))
            next if File.file?(target) && File.file?(stamp) && File.read(stamp) == digest

            FileUtils.rm_f([target, stamp])
            next unless system(Tinyscript.sxml(@workspace), 'xquery', '--allow-file-access', "--param=transcript=#{input.source}",
                               "--param=output=#{target}", 'tests/transcripts/compile.xq', chdir: @root.to_s, out: File::NULL, err: File::NULL)

            File.write(stamp, digest)
          end
        end
      end.each(&:join)
    end

    # One input: nil for a pass, or [status, message, where].
    def run_input(input, dumps)
      prefix = dumps.join(input.key)
      FileUtils.mkdir_p(prefix.dirname)
      case input.kind
      when :cli
        image = "#{prefix}.0.wasm"
        output, = @compiler.run([@compiler.cli.to_s, 'compile', '--out', image, *input.arguments])
        return nil if File.file?(image)

        line = output.lines.first.to_s.sub(/\Atinyscript: /, '').strip
        where = nil
        if (match = line.match(/\A(\S+?:\d+:\d+): (.*)\z/))
          where = Pathname.new(match[1]).basename.to_s
          line = match[2]
        end
        [*self.class.classify(line), where]
      when :replay
        return ['LIMIT', 'transcript does not compile to replay data', nil] unless File.file?(input.arguments.first)

        output, status = @compiler.run([@compiler.replay.to_s, *input.arguments], { 'TA_IMAGE_DUMP' => prefix.to_s }, timeout: 60)
        dumped(prefix) || (status&.success? ? nil : ['runtime', runtime_message(output.lines.first), nil])
      when :scxml
        output, status = @compiler.run([@compiler.scxml.to_s, *input.arguments], { 'TA_IMAGE_DUMP' => prefix.to_s }, timeout: 60)
        dumped(prefix) || (status&.success? ? nil : ['runtime', runtime_message(output.lines.first), nil])
      end
    end

    # The first refusal the image dump wrote for a prefix, as [status, message, where].
    def dumped(prefix)
      refused = Dir["#{prefix}.*.refused"].min_by { |path| path[/\.(\d+)\.refused\z/, 1].to_i }
      return nil unless refused

      text = File.read(refused)
      status, message = self.class.classify(text)
      offset = text[/source (\d+ offset \d+)/, 1]
      [status, message, offset && "source #{offset.sub(' offset ', ' byte ')}"]
    end
  end
end
