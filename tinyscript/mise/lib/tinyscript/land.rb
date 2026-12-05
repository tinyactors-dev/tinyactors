# frozen_string_literal: true

require 'fileutils'
require 'tmpdir'
require_relative 'checks'
require_relative 'spec'
require_relative 'workspace'

module Tinyscript
  # Lands a workspace's change on origin/tinyscript: the change (named
  # paths, every file under tinyscript/, or a patch) and the workspace's
  # specification updates are applied to the current origin/tinyscript in a
  # private index, README.md's Plan table is generated from the result, the
  # tree passes the checks on a clean export (Checks), and the commit is
  # made on origin/tinyscript and pushed. When origin moves meanwhile, the
  # change is applied again on the new commit and checked again (only the
  # quick checks when origin's new commits touch none of its files). Then the
  # shared checkout and the workspace move to the pushed commit.
  class Land
    # Appended to every message that lacks them.
    ATTRIBUTION = ENV.fetch('TINYSCRIPT_ATTRIBUTION', <<~LINES).lines.map(&:chomp).reject(&:empty?)
      Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
      Claude-Session: https://claude.ai/code/session_019Hq4uZ43xsLeLpSBd7339g
    LINES
    ATTEMPTS = 8

    class Failed < StandardError; end

    def initialize(workspace, message:, paths: nil, patch: nil, sanitizers: false, push: true, reset_counts: false, out: $stdout)
      @workspace = workspace
      @git = workspace.git
      @message = Land.message(message)
      @paths = paths
      @patch = patch
      @sanitizers = sanitizers
      @push = push
      @reset_counts = reset_counts
      @out = out
    end

    # `text` with the attribution lines it lacks, after a blank line.
    def self.message(text)
      text = text.to_s.strip
      raise Failed, 'a commit message is needed (-m SUBJECT [-m BODY]... or -F FILE)' if text.empty?

      missing = ATTRIBUTION.reject { |line| text.lines.map(&:strip).include?(line) }
      missing.empty? ? "#{text}\n" : "#{text}\n\n#{missing.join("\n")}\n"
    end

    def run
      base = @workspace.base
      change = @patch ? patch_change(base) : @workspace.change(@paths)
      readme = change.delete(Spec::README)
      change.delete(Checks::COUNTS) # land writes it
      @workspace.refuse_junk(change)
      @workspace.check_specification
      updates = @workspace.updates
      @out.puts "land: #{change.size} file(s)#{readme ? ' and README.md' : ''}, #{updates.size} specification update(s), on #{base[0, 12]}"
      raise Failed, 'nothing to land: the workspace does not differ from its base' if change.empty? && readme.nil? && updates.empty?

      verified = {}
      measured = {}
      checked = nil
      touched = change.keys + (readme ? [Spec::README] : []) + (updates.empty? ? [] : [Spec::DOCUMENT, Spec::README])
      commit = nil
      ATTEMPTS.times do
        target = Workspace.fetch(@git)
        @out.puts "land: origin/tinyscript moved to #{target[0, 12]} since the base; applying the change again" if target != base
        own = @git.changed_paths(base, target, 'tinyscript/mise/lib', 'tinyscript/mise/tasks')
        unless own.empty?
          raise Failed, "origin/tinyscript #{target[0, 12]} changed land's own code (#{own.first(3).join(', ')}), " \
                        'and this run uses the old one: run mise run workspace --refresh, then land again'
        end
        tree = merge(change, readme, updates, base, target)
        raise Failed, "nothing to land: origin/tinyscript #{target[0, 12]} already holds this change" if tree == @git.tree(target)

        unless verified[tree]
          # A retry whose new origin commits touch none of the change's files
          # reruns only the quick checks: the full set passed on the change.
          quick = checked && (@git.changed_paths(checked, target) & touched).empty?
          @out.puts "land: origin moved without touching the change's files; quick checks only" if quick
          checks = Checks.new(@workspace, tree, sanitizers: @sanitizers, quick: quick, out: @out)
          raise Failed, "not landed: a check failed on #{checks.directory}" unless checks.run

          measured.merge!(checks.counts)

          verified[tree] = true
          checked = target
        end
        unless @push
          @out.puts "land: checks passed on tree #{tree[0, 12]}; not pushed (--no-push)"
          return nil
        end
        commit = @git.run('commit-tree', ratchet(tree, target, measured), '-p', target, '-F', '-', input: @message).strip
        break if push(commit)

        @out.puts 'land: origin/tinyscript moved during the checks; again'
        commit = nil
      end
      raise Failed, "not landed: origin moved under #{ATTEMPTS} attempts" unless commit

      @out.puts "land: pushed #{commit} #{@message.lines.first.strip}"
      sync_checkout(commit)
      conflicts = @workspace.rebase!(commit, landed: updates)
      @out.puts "land: the workspace is now based on #{commit[0, 12]}#{conflicts.empty? ? '' : "; conflicts left in #{conflicts.join(', ')}"}"
      commit
    end

private

# `tree` with the counts file written when a count changed. A count
# worse than origin's is refused, unless --reset-counts (the message
# says why), which records it as the new floor.
def ratchet(tree, target, measured)
  entry = @git.entry(target, Checks::COUNTS)
  baseline = Checks.parse_counts(entry&.content)
  worse = Checks.worse(baseline, measured)
  unless worse.empty?
    lines = worse.map { |name| "  #{name}: #{baseline[name]} on origin, #{measured[name]} here" }.join("\n")
    raise Failed, "not landed: counts got worse (the ratchet, #{Checks::COUNTS}):\n#{lines}" unless @reset_counts

    @out.puts "land: counts got worse, recorded as the new floor (--reset-counts):\n#{lines}"
  end
  counts = baseline.merge(measured)
  return tree if counts == baseline && entry

  changed = counts.reject { |name, value| baseline[name] == value }.map { |name, value| "#{name} #{baseline[name] || '-'} -> #{value}" }
  @out.puts "land: counts written: #{changed.join(', ')}"
  index = @workspace.scratch.join("counts-#{Process.pid}.index")
  FileUtils.rm_f(index)
  git = @git.with(index: index)
  git.run('read-tree', tree)
  git.stage(Checks::COUNTS, Git::Entry.new(Checks.format_counts(counts), '100644'))
  git.line('write-tree')
ensure
  FileUtils.rm_f(index) if index
end

    # The change a patch (git diff format, paths from the repository's root) makes to `base`.
    def patch_change(base)
      index = @workspace.scratch.join("patch-#{Process.pid}.index")
      git = @git.with(index: index)
      git.run('read-tree', base)
      git.run('apply', '--cached', File.expand_path(@patch, ENV.fetch('MISE_ORIGINAL_CWD', Dir.pwd)))
      paths = git.run('diff-index', '--cached', '--name-only', '-z', '--no-renames', base).split("\0")
      raise Failed, "#{Spec::DOCUMENT} changes only through mise run spec:update (an XQuery Update file)" if paths.include?(Spec::DOCUMENT)

      paths.to_h do |path|
        listing = git.run('ls-files', '-s', '-z', '--', path).split("\0").first
        next [path, nil] unless listing

        mode, id = listing.split(' ')
        [path, Git::Entry.new(@git.run('cat-file', 'blob', id), mode)]
      end
    ensure
      FileUtils.rm_f(index) if index
    end

    # The tree of `target` with the change, the updates and the Plan table.
    def merge(change, readme, updates, base, target)
      index = @workspace.scratch.join("land-#{Process.pid}.index")
      FileUtils.rm_f(index)
      git = @git.with(index: index)
      git.run('read-tree', target)
      conflicts = []
      change.each do |path, entry|
        merged = merged_entry(path, entry, base, target)
        merged == :conflict ? conflicts << path : git.stage(path, merged)
      end
      specification = @git.entry(target, Spec::DOCUMENT)
      text = Spec.apply(specification.content, updates, sxml: sxml)
      schema = change.fetch(Spec::SCHEMA, nil) || @git.entry(target, Spec::SCHEMA)
      Dir.mktmpdir('tinyscript-land') do |directory|
        File.binwrite(File.join(directory, 'tinyscript.xsd'), schema.content)
        Spec.validate(text, File.join(directory, 'tinyscript.xsd'), sxml: sxml)
      end
      git.stage(Spec::DOCUMENT, Git::Entry.new(text, specification.mode))
      readme_text = merged_readme(readme, base, target)
      conflicts << Spec::README if readme_text == :conflict
      unless conflicts.empty?
        raise Failed, "origin/tinyscript changed these files since the workspace's base, and the change does not merge:\n" \
                      "#{conflicts.map { |path| "  #{path}" }.join("\n")}\n" \
                      'run mise run workspace --refresh, resolve the conflicts in the workspace, and land again'
      end
      current = @git.entry(target, Spec::README)
      git.stage(Spec::README, Git::Entry.new(Spec.with_table(readme_text, Spec.table(text, sxml: sxml)), current.mode))
      git.line('write-tree')
    ensure
      FileUtils.rm_f(index) if index
    end

    # `entry` applied to `target` where the base had `before`: the entry
    # itself, a three-way merge, or :conflict.
    def merged_entry(path, entry, base, target)
      before = @git.entry(base, path)
      now = @git.entry(target, path)
      return entry if now == before || entry == now
      return :conflict unless entry && before && now && entry.mode != '120000'

      merged, conflicts = @git.merge_contents(entry.content, before.content, now.content, ['workspace', 'base', 'origin'])
      conflicts.zero? ? Git::Entry.new(merged, entry.mode) : :conflict
    end

    # README.md without its table: target's, with the workspace's own edit merged in.
    def merged_readme(readme, base, target)
      now = Spec.without_table(@git.entry(target, Spec::README).content)
      return now unless readme

      mine = Spec.without_table(readme.content)
      before = Spec.without_table(@git.entry(base, Spec::README).content)
      return now if mine == before
      return mine if now == before || mine == now

      merged, conflicts = @git.merge_contents(mine, before, now, ['workspace', 'base', 'origin'])
      conflicts.zero? ? merged : :conflict
    end

    def sxml = Tinyscript.sxml(@workspace)

    # Pushes `commit` to origin/tinyscript; false when origin moved (not a
    # fast-forward), retried with backoff on any other failure. Never forced.
    def push(commit)
      Tinyscript.retrying('push') do
        _, errors, status = @git.try('push', '--quiet', Workspace::REMOTE, "#{commit}:refs/heads/#{Workspace::BRANCH}")
        if status.success?
          @git.run('update-ref', Workspace::REMOTE_REF, commit)
          return true
        end
        return false if errors.match?(/non-fast-forward|fetch first|\[rejected\]/)

        raise Failed, errors.strip
      end
    end

    # Moves the shared checkout's HEAD, index and working tree to `commit`,
    # unless another landing moved it past it already. Nobody edits the
    # shared tree, so its files are overwritten.
    def sync_checkout(commit)
      head = @git.line('rev-parse', 'HEAD')
      return if head == commit

      unless @git.ancestor?(head, commit)
        @out.puts "land: the shared checkout is at #{head[0, 12]}, which #{commit[0, 12]} does not follow; left as it is"
        return
      end
      @git.run('update-ref', 'HEAD', commit, head)
      Tinyscript.retrying('sync the shared checkout') do
        @git.run('read-tree', '-u', '--reset', 'HEAD')
        drifted = @git.run('diff-files', '--name-only', '-z')
        @git.run('checkout-index', '-f', '-z', '--stdin', input: drifted) unless drifted.empty?
      end
      @out.puts "land: the shared checkout #{@git.directory} is at #{commit[0, 12]}"
    end
  end
end
