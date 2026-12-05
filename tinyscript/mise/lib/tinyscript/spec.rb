# frozen_string_literal: true

require 'open3'
require 'tmpdir'

module Tinyscript
  # The specification as text: XQuery Update files applied with sxml, the
  # schema check, and README.md's Plan table generated from the plan.
  module Spec
    # Paths in the repository.
    DOCUMENT = 'tinyscript/spec/tinyscript.xml'
    SCHEMA = 'tinyscript/spec/tinyscript.xsd'
    README = 'tinyscript/README.md'

    # The query that writes the table (from this checkout).
    TABLE_QUERY = File.expand_path('../../../spec/readme-table.xq', __dir__)
    TABLE_HEADER = '| Packet | Status | What |'
    # What stands for the table while README.md is merged, so that two
    # landings that each change a packet's row never conflict.
    TABLE_PLACEHOLDER = "@@ the Plan table, generated from spec/tinyscript.xml @@\n"

    class Failed < StandardError; end

    module_function

    def sxml_run(sxml, *arguments)
      output, errors, status = Open3.capture3(sxml, *arguments, binmode: true)
      raise Failed, "#{File.basename(sxml)} #{arguments.join(' ')}: #{errors.empty? ? output : errors}".strip unless status.success?

      output
    end

    # The document `xml` with each XQuery Update file of `updates` applied in order.
    def apply(xml, updates, sxml:)
      return xml if updates.empty?

      Dir.mktmpdir('tinyscript-spec') do |directory|
        file = File.join(directory, 'tinyscript.xml')
        File.binwrite(file, xml)
        updates.each do |update|
          output = sxml_run(sxml, 'xquery', "--context-item=#{file}", update.to_s)
        rescue Failed => e
          raise Failed, "#{File.basename(update.to_s)} does not apply: #{e.message}"
        else
          File.binwrite(file, output)
        end
        File.binread(file)
      end
    end

    # Raises Failed when `xml` is not valid against the schema file `schema`.
    def validate(xml, schema, sxml:)
      Dir.mktmpdir('tinyscript-spec') do |directory|
        file = File.join(directory, 'tinyscript.xml')
        File.binwrite(file, xml)
        sxml_run(sxml, 'validate', "--schema=#{schema}", file)
      end
    end

    # README.md's Plan table for the plan of `xml`, header included.
    def table(xml, sxml:)
      Dir.mktmpdir('tinyscript-spec') do |directory|
        file = File.join(directory, 'tinyscript.xml')
        File.binwrite(file, xml)
        "#{sxml_run(sxml, 'xquery', '--method=text', "--context-item=#{file}", TABLE_QUERY).chomp}\n"
      end
    end

    # `readme` with its table (the header line and the rows that follow it) replaced by `table`.
    def with_table(readme, table)
      lines = readme.lines
      start = lines.index { |line| line.chomp == TABLE_HEADER }
      rows = !start.nil?
      start ||= lines.index(TABLE_PLACEHOLDER) || raise(Failed, "README.md has no Plan table (a line '#{TABLE_HEADER}')")
      finish = start + 1
      finish += 1 while rows && finish < lines.size && lines[finish].start_with?('|')
      (lines[0...start] + [table] + lines[finish..]).join
    end

    def without_table(readme) = with_table(readme, TABLE_PLACEHOLDER)
  end
end
