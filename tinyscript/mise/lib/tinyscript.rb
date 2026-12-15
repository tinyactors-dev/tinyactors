# frozen_string_literal: true

require 'pathname'
require 'etc'
require 'toolchain'

# What Tinyscript's tasks share: the build (tinyscript/build.rb), with the
# pinned toolchain, and the tools they name.
module Tinyscript
  ROOT = Pathname.new(__dir__).join('../..').expand_path
  # The checkout this code runs from: tinyscript/'s parent.
  CHECKOUT = ROOT.parent

  module_function

  # The build directory: --build DIR, else build. Removed from ARGV.
  def build_directory
    index = ARGV.index('--build')
    return 'build' unless index

    ARGV.delete_at(index)
    ARGV.delete_at(index) || abort('--build needs a directory')
  end

  # The sxml binary: $SXML, else sxml on PATH.
  def sxml = ENV['SXML'] || 'sxml'

  # Jobs for one build: half the CPUs, or $JOBS (agents share the machine).
  def jobs = Integer(ENV.fetch('JOBS', [Etc.nprocessors / 2, 1].max))

  # The build of the tree at `root` (Build), with the pinned toolchain. The
  # SCXML programs link tinyactors-core's release build and read the W3C
  # suite, which an export of a commit has not built: with `workspace`,
  # they come from its repository.
  def build(build: build_directory, workspace: nil, root: ROOT, **options)
    require_relative 'tinyscript/build'
    if workspace
      options[:core_lib] ||= workspace.repository.join('tinyactors-core/build/release/lib')
      options[:w3c] ||= workspace.repository.join('tinyactors-test/build/w3c/ecmascript')
    end
    Build.new(root: root, build: build, sxml: sxml, **options)
  end

  # Makes or runs `goals` (Build::GOALS) in the build directory --build names; exits on a failure.
  def run(*goals, build: build_directory, **options)
    build(build: build, **options).run(*goals)
  rescue Build::Failed => e
    abort(e.message)
  end

  # Runs the block, again after 2, 4, 8 and 16 seconds while it raises.
  def retrying(what, attempts: 5)
    attempt = 0
    begin
      yield
    rescue StandardError => e
      attempt += 1
      raise if attempt >= attempts

      warn "#{what}: #{e.message.lines.first&.strip}; again in #{2**attempt} s"
      sleep(2**attempt)
      retry
    end
  end
end
