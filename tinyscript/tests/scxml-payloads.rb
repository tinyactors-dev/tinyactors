# The adapter's own scenarios (tests/scxml-payloads), run as tinyactors-test runs its suite:
# ruby tests/scxml-payloads.rb <driver> <build directory>. Each directory holds .txml charts in the
# W3C IRP notation and a steps.txt (../tinyactors-test/suites/scenarios/README.md); they are
# converted for ECMAScript into the build directory and run with scenario.run on the "tinyscript"
# datamodel. They exercise what the suite's scenarios do not: a payload written out and read back
# (payload_serialize, payload_deserialize) and a value the value table refuses.
require 'pathname'
require_relative '../../tinyactors-test/lib/runner'

driver, build = ARGV
abort 'usage: ruby tests/scxml-payloads.rb <driver> <build directory>' unless driver && build
source = Pathname.new(__dir__).join('scxml-payloads').expand_path
documents = W3C.templates(source, Pathname.new(build).expand_path.join('scxml-payloads'), 'ecmascript')
runner = Runner.new(File.expand_path(driver), datamodel: ENV.fetch('DATAMODEL', 'tinyscript'), kind: 'binding', scenarios: source,
                                              documents: documents)
exit(runner.run(['scenarios']) ? 0 : 1)
