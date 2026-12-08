# frozen_string_literal: true

require 'pathname'
require 'etc'
require 'toolchain'
require 'platform_files'

# What Tinyscript's tasks share: the Makefile, run with the pinned toolchain,
# and the tools they name. A workspace (mise run workspace) and the landing
# (mise run land) are in tinyscript/workspace.rb and tinyscript/land.rb.
module Tinyscript
  ROOT = Pathname.new(__dir__).join('../..').expand_path
  # The checkout (or workspace) this code runs from: tinyscript/'s parent.
  CHECKOUT = ROOT.parent

  module_function

  # The build directory: --build DIR, else build. Removed from ARGV.
  def build_directory
    index = ARGV.index('--build')
    return 'build' unless index

    ARGV.delete_at(index)
    ARGV.delete_at(index) || abort('--build needs a directory')
  end

  # The sxml binary: $SXML, else the one the workspace recorded, else sxml on PATH.
  def sxml(workspace = nil) = ENV['SXML'] || workspace&.sxml || 'sxml'

  # Jobs for one build: half the CPUs, or $JOBS (agents share the machine).
  def jobs = Integer(ENV.fetch('JOBS', [Etc.nprocessors / 2, 1].max))

  # The make variables of a build with the pinned toolchain. The SCXML
  # targets link tinyactors-core's release build and read the W3C suite,
  # which a workspace has not built: they come from its repository.
  def make_variables(build:, workspace: nil)
    environment = Toolchain::Target.host.configure_environment
    variables = ["BUILD=#{build}", "SXML=#{sxml(workspace)}", "CC=#{environment.fetch('CC')}", "AR=#{environment.fetch('AR')}",
                 "AST_GREP=#{Toolchain::Tool[:ast_grep].path}",
                 # The tool's platform files (mise/lib/platform_files.rb), the host's.
                 "PLATFORMS=#{PlatformFiles.suffixes_for(Toolchain::Host.current.target).join(' ')}"]
    if workspace
      variables << "CORE_LIB=#{workspace.repository.join('tinyactors-core/build/release/lib')}"
      variables << "W3C_ECMASCRIPT=#{workspace.repository.join('tinyactors-test/build/w3c/ecmascript')}"
    end
    variables
  end

  # Runs make on `targets` with the host target's compiler and archiver.
  def make(*targets, build: build_directory)
    require_relative 'tinyscript/workspace'
    workspace = Workspace.find(CHECKOUT)
    system('make', '-C', ROOT.to_s, "-j#{jobs}", *make_variables(build: build, workspace: workspace), *targets) || exit(1)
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
