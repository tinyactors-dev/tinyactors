# frozen_string_literal: true

# ruby tools/api-describe.rb HEADER PREFIX [INCLUDE...]: the C API HEADER declares, as JSON on standard output, for
# spec/api-lint.xq to compare with spec/api.xml. Read with the pinned clang (mise/lib/c_api.rb): every
# function whose name starts with PREFIX (its return and parameter types), every PREFIX type (a
# struct's fields, an enum's constants, an alias's type) and every enum constant's value. Tinyscript's
# headers mark no function with an API macro: each declaration with the prefix is the API. INCLUDE
# are the directories HEADER's includes need besides its own.

require 'c_api'
require 'json'

header, prefix, *includes = ARGV
abort 'usage: ruby tools/api-describe.rb HEADER PREFIX [INCLUDE...]' unless header && prefix

# Every prefixed function, annotated or not.
class Declared < CAPI::AST
  def api?(_node) = true

  # A typedef is an enum only when its own type is one: a callback's that returns an enum is an alias.
  def types
    super.to_h do |name, entry|
      node = @decls.find { |decl| decl['kind'] == 'TypedefDecl' && decl['name'] == name }
      type = CAPI.portable(node.dig('type', 'qualType'))
      [name, entry['kind'] == 'enum' && !type.start_with?('enum') ? { 'kind' => 'alias', 'type' => type } : entry]
    end
  end
end

flags = ->(target) { ['--target=' + target, '-ffreestanding', '-std=c11', '-xc', "-I#{File.dirname(header)}", *includes.map { |dir| "-I#{dir}" }] }
ast = Declared.new(CAPI.json(flags.call(CAPI::NATIVE), header), prefix, [])
description = {
  'format' => 'tinyscript-api/1',
  'header' => header,
  'functions' => ast.functions.sort_by { |function| function['name'] }
                    .map { |function| function.slice('name', 'returns', 'params') },
  'types' => ast.types.sort.map { |name, entry| { 'name' => name, **entry } },
  'constants' => CAPI.constants(header, ast, flags, prefix, [])
}
puts JSON.pretty_generate(description)
