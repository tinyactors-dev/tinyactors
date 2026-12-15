# frozen_string_literal: true

require 'open3'
require 'tmpdir'

module Tinyscript
  # The repository a workspace lands in, run through git with an optional
  # private index (GIT_INDEX_FILE) and work tree. Every call raises
  # Git::Failed with the command and its output when git fails, except
  # `try`, which answers the status.
  class Git
    class Failed < StandardError; end

    # A file of a commit or of a change: its bytes and its mode.
    Entry = Struct.new(:content, :mode) do
      def executable? = mode == '100755'
    end

    attr_reader :directory

    def initialize(directory, index: nil, work_tree: nil)
      @directory = directory.to_s
      @index = index&.to_s
      @work_tree = work_tree&.to_s
    end

    # The same repository with a private index (and work tree).
    def with(index:, work_tree: nil) = Git.new(@directory, index: index, work_tree: work_tree)

    def try(*arguments, input: nil)
      command = ['git', '-C', @directory]
      command += ['--work-tree', @work_tree] if @work_tree
      environment = @index ? { 'GIT_INDEX_FILE' => @index } : {}
      Open3.capture3(environment, *command, *arguments, stdin_data: input, binmode: true)
    end

    def run(*arguments, input: nil)
      output, errors, status = try(*arguments, input: input)
      raise Failed, "git #{arguments.join(' ')}: #{errors.empty? ? output : errors}".strip unless status.success?

      output
    end

    def line(*arguments) = run(*arguments).strip

    def commit(revision) = line('rev-parse', '--verify', "#{revision}^{commit}")

    def tree(revision) = line('rev-parse', '--verify', "#{revision}^{tree}")

    def ancestor?(older, newer) = try('merge-base', '--is-ancestor', older, newer)[2].success?

    # The file at `path` of `revision`, or nil when it has none.
    def entry(revision, path)
      listing = run('ls-tree', '-z', revision, '--', path).split("\0").first
      return nil unless listing

      mode, type, id = listing.split("\t", 2).first.split(' ')
      return nil unless type == 'blob'

      Entry.new(run('cat-file', 'blob', id), mode)
    end

    # The paths that differ between two revisions (renames as a deletion and an addition).
    def changed_paths(from, to, *pathspec)
      run('diff', '--name-only', '-z', '--no-renames', from, to, '--', *pathspec).split("\0")
    end

    def write_blob(content) = run('hash-object', '-w', '--stdin', input: content).strip

    # Puts `entry` (nil: removes the path) into the index.
    def stage(path, entry)
      if entry
        run('update-index', '--add', '--cacheinfo', "#{entry.mode},#{write_blob(entry.content)},#{path}")
      else
        run('update-index', '--force-remove', '--', path)
      end
    end

    # A three-way merge of file contents: answers [merged, conflicts].
    def merge_contents(ours, base, theirs, labels)
      Dir.mktmpdir('tinyscript-merge') do |directory|
        files = { 'ours' => ours, 'base' => base, 'theirs' => theirs }.map do |name, content|
          File.join(directory, name).tap { |file| File.binwrite(file, content) }
        end
        output, errors, status = Open3.capture3('git', 'merge-file', '-p', *labels.flat_map { |label| ['-L', label] }, *files, binmode: true)
        raise Failed, "git merge-file: #{errors}" if status.exitstatus.nil? || status.exitstatus.negative? || status.exitstatus > 127

        [output, status.exitstatus]
      end
    end
  end
end
