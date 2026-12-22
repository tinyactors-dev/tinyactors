# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'net/http'
require 'uri'
require 'toolchain'

module Toolchain
  # The official C SDK, used only by Tinyscript's CLI. Host builds use the
  # GNU/Linux SDK against glibc; Linux releases use the separate musl SDK
  # and link statically. Never let -lwasmtime choose the SDK's shared library.
  class Wasmtime
    VERSION = '51.0.0'
    URL = "https://github.com/bytecodealliance/wasmtime/releases/download/v#{VERSION}"
    # GitHub's SHA-256 asset digests for the official v51.0.0 release.
    SHA256 = {
      'aarch64-linux' => 'd18377afebb814a356119bb1b4de6b9aac7fec3151bf3d7ba112532c58b1506c',
      'x86_64-linux' => '515694e57d8b376f536280a7343a69b976e83d1ce6fb57bdb87c658b18b356d3',
      'aarch64-musl' => '93738de97b46226a5a3eec4c3f6a6c22371335494fffff517544278eb94622b8',
      'x86_64-musl' => 'fcadb408593d3eaa4cd750613a461b57f52ca37ed55e223d77cde367bdce25ba',
      'aarch64-macos' => '2965f060948d38c635580a4a36b58947069d07109c82fcc871a3dc9abf542438',
      'x86_64-macos' => '76bee3c784e37a69b6bc5502846bab05ffdae2a2931f5741c98caa2a2961eb48'
    }.freeze

    attr_reader :target, :directory

    def initialize(target:, cache:)
      @target = target
      platform = if target.macos?
                   "#{target.arch}-macos"
                 elsif target.linux?
                   "#{target.arch}-#{target.name == 'host' ? 'linux' : 'musl'}"
                 else
                   raise Error, "Wasmtime's C SDK does not support #{target}"
                 end
      @sha256 = SHA256.fetch(platform)
      @base = "wasmtime-v#{VERSION}-#{platform}-c-api"
      @cache = Pathname.new(cache).expand_path
      @directory = @cache.join(@base)
    end

    def include_directory = @directory.join('include')
    def archive = @directory.join('lib/libwasmtime.a')
    def license = @directory.join('LICENSE')

    # The pinned macOS archives' undefined symbols are supplied by
    # libSystem: no CoreFoundation imports, despite upstream's generic
    # CMake flags. Linux uses pthread/dl/m; zig's static musl link also
    # needs its bundled LLVM unwinder for Rust's _Unwind_* references.
    def link_flags
      [archive.to_s, *(target.linux? ? %w[-pthread -ldl -lm] : []),
       *(%w[-lunwind -static] if target.linux? && target.name != 'host')]
    end

    # A lock and atomic rename allow concurrent build directories to share
    # one verified download. A stopped extraction never becomes a cache hit.
    def fetch
      FileUtils.mkdir_p(@cache)
      @cache.join("#{@base}.lock").open('a') do |lock|
        lock.flock(File::LOCK_EX)
        tarball = @cache.join("#{@base}.tar.xz")
        unless tarball.file?
          temp = Pathname.new("#{tarball}.tmp-#{Process.pid}")
          begin
            download(URI("#{URL}/#{tarball.basename}"), temp)
            verify(temp)
            File.rename(temp, tarball)
          ensure
            FileUtils.rm_f(temp)
          end
        end
        verify(tarball)
        marker = @directory.join('.complete')
        required = %w[include/wasmtime.h include/wasmtime/conf.h lib/libwasmtime.a LICENSE]
        unless marker.file? && marker.read == @sha256 && required.all? { |name| @directory.join(name).file? }
          temp = @cache.join("#{@base}.extract-#{Process.pid}")
          begin
            FileUtils.rm_rf(temp)
            FileUtils.mkdir_p(temp)
            Tool[:tar].run('-xf', tarball, '-I', Tool[:xz].path, '-C', temp)
            unpacked = temp.join(@base)
            required.each do |name|
              raise Error, "#{tarball}: missing #{name}" unless unpacked.join(name).file?
            end
            unpacked.join('.complete').write(@sha256)
            FileUtils.rm_rf(@directory)
            File.rename(unpacked, @directory)
          ensure
            FileUtils.rm_rf(temp)
          end
        end
      end
      self
    end

    private

    def verify(path)
      return if Digest::SHA256.file(path).hexdigest == @sha256

      raise Error, "#{path}: Wasmtime #{VERSION} SHA-256 mismatch; remove this file and retry"
    end

    def download(uri, path, redirects = 5)
      raise Error, "Wasmtime download must use HTTPS: #{uri}" unless uri.scheme == 'https'

      Net::HTTP.start(uri.host, uri.port, use_ssl: true, open_timeout: 30, read_timeout: 120) do |http|
        http.request(Net::HTTP::Get.new(uri)) do |response|
          case response
          when Net::HTTPRedirection
            raise Error, 'too many Wasmtime download redirects' unless redirects.positive?

            download(URI.join(uri, response.fetch('location')), path, redirects - 1)
          when Net::HTTPSuccess
            path.open('wb') { |output| response.read_body { |chunk| output.write(chunk) } }
          else
            raise Error, "Wasmtime download: HTTP #{response.code} from #{uri.host}"
          end
        end
      end
    end
  end
end
