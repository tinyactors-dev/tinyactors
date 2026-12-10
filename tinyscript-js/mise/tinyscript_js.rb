# frozen_string_literal: true

# What @tinyactors/tinyscript's tasks share: paths, parallel compilation, and
# running child commands.
require 'etc'
require 'pathname'
require 'toolchain'

module TinyscriptJSPackage
  ROOT = Pathname.new(__dir__).parent
  REPO = ROOT.parent
  TINYSCRIPT = REPO.join('tinyscript')
  TINYPARSE = REPO.join('tinyparse')
  BUILD = ROOT.join('build')
  WASM = ROOT.join('tinyscript.wasm')
  RUNTIME_WASM = ROOT.join('tinyscript-runtime.wasm')

  # Objects belonging solely to the compiler; omitted from tinyscript-runtime.wasm
  # (mirrors tinyscript/mise/lib/tinyscript/build.rb's COMPILE_NAMES).
  COMPILE_NAMES = %w[binding code commonjs compiler discovery emit emit-bc estree hints imports ir ir-opt
                     literal place protocol resolve shadow source].freeze

  module_function

  def run(*command, chdir: ROOT, env: {})
    pid = Process.spawn(env, *command.map(&:to_s), chdir: chdir.to_s)
    _pid, status = Process.wait2(pid)
    exit(status.exitstatus || 1) unless status.success?
  end

  def jobs
    Integer(ENV.fetch('JOBS', [Etc.nprocessors / 2, 1].max))
  end
end
