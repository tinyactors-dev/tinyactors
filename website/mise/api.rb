# frozen_string_literal: true

require 'base64'
require 'digest'
require 'fileutils'
require 'json'

# The API references (/docs/node/, /docs/python/), made from the published
# packages' own declarations: the version of each that the site's examples
# pin (their package-lock.json, their uv.lock), as the CLI section is made
# from the command mise.toml pins. @tinyactors/node's index.d.ts comes
# from the tarball its lockfiles resolve, checked against their integrity,
# and is read by tools/api-node.mjs (TypeScript's parser); tinyactors's
# module is imported from PyPI's wheel by uv in the example that pins it,
# and read by tools/api-python.py (inspect). Both write the same XML,
# which render/site.xsl turns into the page of each <api>.
module Website
  module API
    DIR = BUILD.join('api')
    # Every package's reference, one document (the stylesheet's api param).
    DOCUMENT = DIR.join('api.xml')

    module_function

    # The pages that hold an <api>, and the package each names.
    def packages = Website.documents.flat_map { |document| document.read.scan(/<api\s[^>]*package="([^"]+)"/).flatten }.uniq

    # @tinyactors/node as the examples' lockfiles pin it: its version, the
    # tarball and its integrity, the same in every lockfile.
    def node_pin
      pins = EXAMPLES.glob('*/package-lock.json').filter_map do |lock|
        JSON.parse(lock.read).dig('packages', 'node_modules/@tinyactors/node')&.slice('version', 'resolved', 'integrity')
      end.uniq
      Website.fail!('no example pins @tinyactors/node') if pins.empty?
      Website.fail!("the examples pin @tinyactors/node at #{pins.map { |pin| pin['version'] }.uniq.join(' and ')}") if pins.size > 1
      pins.first
    end

    # The index.d.ts of that tarball, downloaded once into
    # build/api/node-<version>/.
    def node_declarations
      pin = node_pin
      dir = DIR.join("node-#{pin['version']}")
      file = dir.join('package/index.d.ts')
      return [file, pin['version']] if file.file?

      tarball = Website.download(pin['resolved'])
      algorithm, digest = pin['integrity'].split('-', 2)
      Website.fail!("@tinyactors/node #{pin['version']}: integrity #{algorithm}, not sha512") unless algorithm == 'sha512'
      Website.fail!("#{pin['resolved']}: its SHA-512 is not the lockfiles' integrity") unless Base64.strict_encode64(Digest::SHA512.digest(tarball)) == digest
      FileUtils.mkdir_p(dir)
      Toolchain::Tool[:tar].run('-xz', '-C', dir, 'package/index.d.ts', stdin: tarball, binary: true)
      [file, pin['version']]
    end

    # tinyactors as the example that pins it (uv.lock) has it: that
    # example's directory and the version.
    def python_pin
      pins = EXAMPLES.glob('*/uv.lock').filter_map do |lock|
        version = lock.read[/^\[\[package\]\]\nname = "tinyactors"\nversion = "([^"]+)"/, 1]
        [lock.dirname, version] if version
      end
      Website.fail!('no example pins tinyactors') if pins.empty?
      versions = pins.map(&:last).uniq
      Website.fail!("the examples pin tinyactors at #{versions.join(' and ')}") if versions.size > 1
      pins.first
    end

    def node!
      file, version = node_declarations
      out, ok = Website.capture('node', ROOT.join('tools/api-node.mjs'), file, '@tinyactors/node', version)
      Website.fail!("tools/api-node.mjs failed:\n#{out}") unless ok
      out
    end

    def python!
      project, version = python_pin
      out, ok = Website.capture('uv', 'run', '--quiet', '--frozen', '--project', project, 'python', '-I',
                                ROOT.join('tools/api-python.py'), 'tinyactors', 'tinyactors', version)
      Website.fail!("tools/api-python.py failed:\n#{out}") unless ok
      out
    end

    MAKERS = { '@tinyactors/node' => :node!, 'tinyactors' => :python! }.freeze

    # build/api/api.xml: the reference of each package a page names, by
    # its name. Returns its path.
    def capture!
      parts = packages.map do |name|
        maker = MAKERS[name] or Website.fail!("an <api> names #{name}, whose reference the build cannot make (mise/api.rb, MAKERS)")
        send(maker).sub(/\A<\?xml[^>]*\?>\s*/, '')
      end
      FileUtils.mkdir_p(DIR)
      DOCUMENT.write(%(<?xml version="1.0" encoding="UTF-8"?>\n<apis>\n#{parts.join}</apis>\n))
      puts "website: API references: #{packages.join(', ')}"
      DOCUMENT
    end
  end
end
