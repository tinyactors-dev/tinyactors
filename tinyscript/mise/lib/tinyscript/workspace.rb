# frozen_string_literal: true

require 'fileutils'
require 'open3'
require 'pathname'
require 'toolchain'

module Tinyscript
  # The git checkout a task runs in: its repository, its HEAD (the base a
  # task compares the working tree with), and clean exports of its commits.
  class Workspace
    SCRATCH = 'tinyscript/build/clean'
    REMOTE = 'origin'
    BRANCH = 'main'
    REMOTE_REF = "refs/remotes/#{REMOTE}/#{BRANCH}".freeze
    # What an export holds: Tinyscript and the projects its build reads.
    PROJECTS = %w[tinyscript tinyparse tinyactors-core tinyxml].freeze

    class Failed < StandardError; end

    attr_reader :repository, :base

    # The checkout this code runs from, or nil outside git.
    def self.current
      output, _, status = Open3.capture3('git', '-C', Tinyscript::CHECKOUT.to_s, 'rev-parse', '--show-toplevel')
      status.success? ? new(output.strip) : nil
    end

    def initialize(repository)
      @repository = Pathname.new(repository)
      @base = commit('HEAD')
    end

    # git's output, or Failed with the command and what it said.
    def git(*arguments)
      output, errors, status = Open3.capture3('git', '-C', @repository.to_s, *arguments)
      raise Failed, "git #{arguments.join(' ')}: #{errors.empty? ? output : errors}".strip unless status.success?

      output
    end

    def commit(revision) = git('rev-parse', '--verify', "#{revision}^{commit}").strip

    # Writes PROJECTS as `revision` has them into `directory`.
    def export(revision, directory)
      statuses = Open3.pipeline(['git', '-C', @repository.to_s, 'archive', revision, *PROJECTS],
                                [Toolchain::Tool[:tar].path, '-x', '-f', '-', '-C', directory.to_s])
      raise Failed, "could not export #{revision} into #{directory}" unless statuses.all?(&:success?)
    end

    # A commit to compare the checkout with ('base', 'origin/main' or any
    # revision), exported once beside the checkout into cg-<commit> (what
    # callgrind:compare and images build in): [commit, directory].
    def reference_export(reference)
      if reference == 'origin/main'
        Tinyscript.retrying("fetch #{REMOTE} #{BRANCH}") { git('fetch', '--quiet', REMOTE, "+refs/heads/#{BRANCH}:#{REMOTE_REF}") }
      end
      commit = case reference
               when 'base' then @base
               when 'origin/main' then commit(REMOTE_REF)
               else commit(reference)
               end
      directory = @repository.parent.join("cg-#{commit}")
      unless directory.join('tinyscript/spec/tinyscript.xml').file?
        FileUtils.mkdir_p(directory)
        export(commit, directory)
      end
      [commit, directory]
    end

    # Where a clean export of a commit is built and counted (mise run counts).
    def scratch
      @repository.join(SCRATCH).tap { |directory| FileUtils.mkdir_p(directory) }
    end
  end
end
