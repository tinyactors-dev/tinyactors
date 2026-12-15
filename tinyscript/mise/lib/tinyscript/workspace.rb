# frozen_string_literal: true

require 'fileutils'
require 'json'
require 'open3'
require 'pathname'
require 'tmpdir'
require 'toolchain'
require_relative 'git'
require_relative 'spec'

module Tinyscript
  # An agent's private workspace: an export of origin/main (not a
  # checkout and not a worktree) with the commit it was exported from, its
  # base, recorded in .workspace.json, and the XQuery Update files of its
  # specification edits in .spec-updates/. mise run land, which landed a
  # workspace's change, is removed (d-land-retired): the tasks use this class
  # to find sxml and the repository, and the rest has no caller
  # (work item w-counts-ratchet-gate).
  class Workspace
    METADATA = '.workspace.json'
    UPDATES = '.spec-updates'
    SCRATCH = 'tinyscript/build/clean'
    REMOTE = 'origin'
    BRANCH = 'main'
    REMOTE_REF = "refs/remotes/#{REMOTE}/#{BRANCH}".freeze

    # Files a landing refuses: merge leftovers and editor backups.
    JUNK = [/\.orig\z/, /\.rej\z/, /\.sw[a-p]\z/, /~\z/, /\A\.#/, /\A#.*#\z/, /\.bak\z/, /\A\.DS_Store\z/].freeze

    class Failed < StandardError; end

    attr_reader :directory, :repository
    attr_accessor :base, :sxml

    # The workspace that holds `start` (a directory), or nil.
    def self.find(start)
      Pathname.new(start).expand_path.ascend do |directory|
        return new(directory) if directory.join(METADATA).file?
      end
      nil
    end

    # The workspace named by --workspace DIR (removed from ARGV), else the
    # one around the directory mise was run from, else around this checkout,
    # else the checkout itself, based on its HEAD: a task that compares with
    # the base then shows the working tree's own change.
    def self.current(arguments = ARGV)
      index = arguments.index('--workspace')
      if index
        arguments.delete_at(index)
        directory = arguments.delete_at(index) or raise Failed, '--workspace needs a directory'
        return find(directory) || raise(Failed, "#{directory} is not a workspace (no #{METADATA})")
      end
      find(ENV.fetch('MISE_ORIGINAL_CWD', Dir.pwd)) || find(Tinyscript::CHECKOUT) || checkout
    end

    # The checkout this code runs from as a workspace based on its HEAD, or nil outside git.
    def self.checkout
      repository = checkout_repository or return nil
      new(Tinyscript::CHECKOUT, repository: repository, base: Git.new(repository).commit('HEAD'))
    end

    # The repository of the checkout this code runs from, when it is one.
    def self.checkout_repository
      output, _, status = Open3.capture3('git', '-C', Tinyscript::CHECKOUT.to_s, 'rev-parse', '--show-toplevel')
      status.success? ? Pathname.new(output.strip) : nil
    end

    # Fetches origin/main into `repository`, retried with backoff.
    def self.fetch(git)
      Tinyscript.retrying("fetch #{REMOTE} #{BRANCH}") { git.run('fetch', '--quiet', REMOTE, "+refs/heads/#{BRANCH}:#{REMOTE_REF}") }
      git.commit(REMOTE_REF)
    end

    # Exports `commit` of `repository` into `directory`, an empty or new directory.
    def self.create(directory, repository:, commit:, sxml:)
      directory = Pathname.new(directory).expand_path
      raise Failed, "#{directory} exists and is not empty" if directory.directory? && !directory.empty?

      FileUtils.mkdir_p(directory)
      export(Git.new(repository), commit, directory)
      workspace = new(directory, repository: repository, base: commit, sxml: sxml)
      workspace.save
      workspace
    end

    # Writes the files of `revision` (all, or `paths` of it) into `directory`.
    def self.export(git, revision, directory, paths = [])
      statuses = Open3.pipeline(['git', '-C', git.directory, 'archive', revision, *paths],
                                [Toolchain::Tool[:tar].path, '-x', '-f', '-', '-C', directory.to_s])
      raise Failed, "could not export #{revision} into #{directory}" unless statuses.all?(&:success?)
    end

    # Records a directory exported by hand from `base` as a workspace.
    def self.adopt(directory, repository:, base:, sxml:)
      workspace = new(Pathname.new(directory).expand_path, repository: repository, base: base, sxml: sxml)
      workspace.save
      workspace
    end

    def initialize(directory, repository: nil, base: nil, sxml: nil)
      @directory = Pathname.new(directory)
      metadata = @directory.join(METADATA).file? ? JSON.parse(@directory.join(METADATA).read) : {}
      @repository = Pathname.new(repository || metadata.fetch('repository'))
      @base = base || metadata.fetch('base')
      @sxml = sxml || metadata['sxml']
    end

    def save
      @directory.join(METADATA).write("#{JSON.pretty_generate({ 'repository' => @repository.to_s, 'base' => @base, 'sxml' => @sxml }.compact)}\n")
      @directory.join('.base').write("#{@base}\n")
    end

    def git = Git.new(@repository)

    # A commit to compare the workspace with ('base', 'origin/main' or
    # any revision), exported once beside the shared checkout into
    # cg-<commit> (what callgrind:compare and images build in): [commit, directory].
    def reference_export(reference)
      require_relative 'checks'
      Workspace.fetch(git) if reference == 'origin/main'
      commit = case reference
               when 'base' then @base
               when 'origin/main' then git.commit(REMOTE_REF)
               else git.commit(reference)
               end
      directory = @repository.parent.join("cg-#{commit}")
      unless directory.join('tinyscript/spec/tinyscript.xml').file?
        FileUtils.mkdir_p(directory)
        Workspace.export(git, commit, directory, Checks::PROJECTS)
      end
      [commit, directory]
    end

    def scratch
      @directory.join(SCRATCH).tap { |directory| FileUtils.mkdir_p(directory) }
    end

    # --- the specification's updates -----------------------------------

    def updates = Dir[@directory.join(UPDATES, '*.xq').to_s].sort.map { |file| Pathname.new(file) }

    # Keeps `file` as the next update, numbered so that they apply in order.
    def record_update(file)
      FileUtils.mkdir_p(@directory.join(UPDATES))
      number = (updates.map { |update| update.basename.to_s.to_i }.max || 0) + 1
      target = @directory.join(UPDATES, format('%04d-%s', number, File.basename(file.to_s).sub(/\A\d{4}-/, '')))
      FileUtils.cp(file.to_s, target)
      target
    end

    def clear_updates = updates.each(&:delete)

    # --- files -----------------------------------------------------------

    def read(path)
      file = @directory.join(path)
      return Git::Entry.new(File.readlink(file), '120000') if file.symlink?
      return nil unless file.file?

      Git::Entry.new(file.binread, file.executable? ? '100755' : '100644')
    end

    def write(path, entry)
      file = @directory.join(path)
      if entry.nil?
        FileUtils.rm_f(file)
      elsif entry.mode == '120000'
        FileUtils.mkdir_p(file.dirname)
        FileUtils.rm_f(file)
        File.symlink(entry.content, file)
      else
        FileUtils.mkdir_p(file.dirname)
        file.binwrite(entry.content)
        file.chmod(entry.executable? ? 0o755 : 0o644)
      end
    end

    # A path named on the command line, as a path of the repository.
    def repository_path(name)
      origin = Pathname.new(ENV.fetch('MISE_ORIGINAL_CWD', Dir.pwd)).expand_path
      relative_to = origin.to_s.start_with?("#{@directory}/") || origin == @directory ? origin : @directory
      absolute = Pathname.new(name).expand_path(relative_to)
      unless absolute.to_s.start_with?("#{@directory}/")
        raise Failed, "#{name} is not in the workspace #{@directory}"
      end

      absolute.relative_path_from(@directory).to_s
    end

    # --- the change ------------------------------------------------------

    # The workspace's change against its base: { path => Entry, or nil for
    # a removed file }, without the specification, which changes only
    # through the updates. With `paths`, the files (or the files under the
    # directories) they name; without, every file under tinyscript/ that
    # git would not ignore.
    def change(paths = nil)
      names = paths ? named_files(paths) : scanned_files
      names.reject { |path| path == Spec::DOCUMENT }.sort.each_with_object({}) do |path, change|
        entry = read(path)
        before = git.entry(@base, path)
        change[path] = entry unless entry == before
      end
    end

    def named_files(paths)
      paths.flat_map do |name|
        path = repository_path(name)
        raise Failed, "#{Spec::DOCUMENT} changes only through mise run spec:update (an XQuery Update file)" if path == Spec::DOCUMENT

        file = @directory.join(path)
        tracked = git.run('ls-tree', '-r', '-z', '--name-only', @base, '--', path).split("\0")
        if file.directory?
          scanned_files(path)
        elsif file.file? || file.symlink? || !tracked.empty?
          [path]
        else
          raise Failed, "#{name}: no such file in the workspace or its base"
        end
      end.uniq
    end

    # The files under `pathspec` that differ from the base, as git sees them
    # (what .gitignore names is left out).
    def scanned_files(pathspec = 'tinyscript')
      index = scratch.join("scan-#{Process.pid}.index")
      FileUtils.rm_f(index)
      scan = git.with(index: index, work_tree: @directory)
      scan.run('read-tree', @base)
      scan.run('add', '-A', '--', pathspec)
      scan.run('diff-index', '--cached', '--name-only', '-z', '--no-renames', @base, '--', pathspec).split("\0")
    ensure
      FileUtils.rm_f(index) if index
    end

    # Raises Failed when the change holds a merge leftover, an editor's
    # backup or a build output: a file under a directory named build that
    # the base does not track.
    def refuse_junk(change)
      junk = change.keys.select do |path|
        parts = path.split('/')
        JUNK.any? { |pattern| parts.last.match?(pattern) } ||
          (parts[0...-1].include?('build') && git.entry(@base, path).nil?)
      end
      unless junk.empty?
        raise Failed, "refusing files that look like leftovers or build outputs:\n#{junk.map { |path| "  #{path}" }.join("\n")}\n" \
                      'remove them from the workspace, or leave them out of the paths you land'
      end

      refuse_conflicts(change)
    end

    # The markers a three-way merge leaves (`--refresh` writes them with the
    # labels workspace and origin): a file that holds one was never resolved.
    CONFLICT = /^(<{7}|>{7})( |$)/

    def refuse_conflicts(change)
      marked = change.select do |path, entry|
        next false unless entry
        before = git.entry(@base, path)
        text = entry.content.b
        text.match?(CONFLICT) && !(before && before.content.b.match?(CONFLICT))
      end.keys
      return if marked.empty?

      raise Failed, "refusing files with merge conflict markers:\n#{marked.map { |path| "  #{path}" }.join("\n")}\n" \
                    'resolve the conflicts in the workspace (keep both sides where both changed), and land again'
    end

    # The specification as the workspace's updates make it from its base;
    # raises Failed when the workspace's copy differs (an edit by hand).
    def check_specification
      expected = Spec.apply(git.entry(@base, Spec::DOCUMENT).content, updates, sxml: Tinyscript.sxml(self))
      actual = read(Spec::DOCUMENT)&.content
      return if expected == actual

      raise Failed, "#{Spec::DOCUMENT} differs from its base with #{UPDATES}/ applied: it was edited by hand. " \
                    'Change it only with mise run spec:update FILE.xq (restore it from the base and apply the updates again)'
    end

    # --- moving to a new base ---------------------------------------------

    # Moves the workspace onto `target`: each file changed upstream since the
    # base takes the new version, or a three-way merge where the workspace
    # changed it too (conflict markers, reported, where both did); the
    # specification is target's with the updates applied again (none after
    # a landing: `landed`, the updates it holds, are gone; one written while
    # it ran stays), and PLAN.md's table is generated again.
    # Answers the paths left in conflict.
    def rebase!(target, landed: false)
      old = @base
      conflicts = []
      check_specification unless landed
      # Only the updates that landed: one written while the land ran stays.
      landed.each { |file| file.delete if file.exist? } if landed
      git.changed_paths(old, target).each do |path|
        next if [Spec::DOCUMENT, Spec::PLAN].include?(path)

        conflicts << path unless move_file(path, old, target)
      end
      specification = git.entry(target, Spec::DOCUMENT)
      begin
        write(Spec::DOCUMENT, Git::Entry.new(Spec.apply(specification.content, updates, sxml: Tinyscript.sxml(self)), specification.mode))
      rescue Spec::Failed => e
        conflicts << "#{Spec::DOCUMENT} (#{e.message})"
      end
      conflicts << Spec::PLAN unless move_plan(old, target)
      @base = target
      save
      conflicts
    end

    private

    def move_file(path, old, target)
      ours = read(path)
      before = git.entry(old, path)
      after = git.entry(target, path)
      if ours == before
        write(path, after)
      elsif ours != after
        return false unless ours && before && after

        merged, conflicts = git.merge_contents(ours.content, before.content, after.content, ['workspace', 'base', 'origin'])
        write(path, Git::Entry.new(merged, ours.mode))
        return conflicts.zero?
      end
      true
    end

    def move_plan(old, target)
      ours = read(Spec::PLAN)
      before = Spec.without_table(git.entry(old, Spec::PLAN).content)
      after = Spec.without_table(git.entry(target, Spec::PLAN).content)
      mine = Spec.without_table(ours.content)
      merged, conflicts = if mine == before then [after, 0]
                          elsif mine == after then [mine, 0]
                          else git.merge_contents(mine, before, after, ['workspace', 'base', 'origin'])
                          end
      table = Spec.table(read(Spec::DOCUMENT).content, sxml: Tinyscript.sxml(self))
      write(Spec::PLAN, Git::Entry.new(Spec.with_table(merged, table), ours.mode))
      conflicts.zero?
    end
  end
end
