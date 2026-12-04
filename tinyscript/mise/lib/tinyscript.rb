# frozen_string_literal: true

require 'pathname'
require 'etc'
require 'toolchain'

# What Tinyscript's tasks share: the Makefile, run with the pinned toolchain.
module Tinyscript
  ROOT = Pathname.new(__dir__).join('../..').expand_path

  module_function

  # The build directory: --build DIR, else build. Removed from ARGV.
  def build_directory
    index = ARGV.index('--build')
    return 'build' unless index

    ARGV.delete_at(index)
    ARGV.delete_at(index) || abort('--build needs a directory')
  end

  def sxml = ENV.fetch('SXML', 'sxml')

  # Runs make on `targets` with the host target's compiler and archiver.
  def make(*targets, build: build_directory)
    environment = Toolchain::Target.host.configure_environment
    variables = ["BUILD=#{build}", "SXML=#{sxml}", "CC=#{environment.fetch('CC')}", "AR=#{environment.fetch('AR')}"]
    system('make', '-C', ROOT.to_s, "-j#{[Etc.nprocessors / 2, 1].max}", *variables, *targets) || exit(1)
  end
end
