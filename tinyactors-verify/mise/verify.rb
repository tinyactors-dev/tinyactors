# frozen_string_literal: true

require 'base64'
require 'fileutils'
require 'net/http'
require 'pathname'
require 'shellwords'
require 'tmpdir'
require 'toolchain'

# What the verify tasks share: the exe VM ta-verify that runs `verify
# server` at https://ta-verify.exe.xyz, reached through exe's HTTP API
# (POST https://exe.dev/exec, the body an exe command), as
# tinyactors-support reaches ta-mcp (tinyactors-support/mise/support.rb).
# The API key is EXE_API_KEY, which fnox reads from 1Password (the root
# fnox.toml); a task re-runs itself under fnox when the key is not set.
module Verify
  ROOT = Pathname.new(__dir__).join('..').expand_path
  REPO = ROOT.parent
  VM = 'ta-verify'
  HOME = '/home/exedev'
  PORT = 8000 # exe's proxy forwards to it
  PUBLIC_URL = 'https://ta-verify.exe.xyz'
  # The repository paths a release holds, in the repository's layout, so a
  # world's relative paths to the applications it loads still resolve.
  # Add an application's directory here when a world loads it.
  PATHS = %w[
    tinyactors-verify
    tinyactors-support/charts
    tinyactors-support/lib
    tinyactors-support/obsidian/charts
  ].freeze
  # What the service runs, relative to the release: `verify server` with
  # the world it opens. Change WORLD when the deployed world changes.
  WORLD = 'tinyactors-verify/worlds/obsidian'
  # The core's command, which reads the images (tinyactors-verify/mise.toml
  # pins the same version): the release's static Linux binary, checked
  # against the release's SHA256SUMS.
  CORE_VERSION = '0.7.0'
  CORE_RELEASE = "https://github.com/tinyactors-dev/tinyactors-core/releases/download/v#{CORE_VERSION}"
  CORE_ARCHIVE = "tinyactors-core-#{CORE_VERSION}-x86_64-linux"

  # The units the book's lab left on the VM, retired at each deploy.
  RETIRED = %w[ta-verify ta-verify-desk superstack@guarded superstack@stale].freeze

  module_function

  def fail!(message)
    abort "verify: #{message}"
  end

  # Re-runs the task under fnox when EXE_API_KEY is missing.
  def secrets!
    return if ENV['EXE_API_KEY'].to_s != ''
    if ENV['VERIFY_UNDER_FNOX'].nil? && system('sh', '-c', 'command -v fnox', out: File::NULL)
      exec({ 'VERIFY_UNDER_FNOX' => '1' }, 'fnox', 'exec', '--', $PROGRAM_NAME, *ARGV)
    end
    fail!('EXE_API_KEY is not set (fnox exec -- mise run ...)')
  end

  # An exe command, as `ssh exe.dev <command>` would run it; answers its output.
  def exe(command, timeout: 300)
    uri = URI('https://exe.dev/exec')
    request = Net::HTTP::Post.new(uri, 'Authorization' => "Bearer #{ENV.fetch('EXE_API_KEY')}")
    request.body = command
    response = Net::HTTP.start(uri.host, uri.port, use_ssl: true, read_timeout: timeout) { |http| http.request(request) }
    fail!("exe: #{response.code} #{response.body[0, 300]}") unless response.is_a?(Net::HTTPSuccess)
    response.body
  end

  # A bash script run on the VM as exedev (sudo needs no password there).
  def vm(script, timeout: 300)
    exe("ssh #{VM} echo #{Base64.strict_encode64(script)} | base64 -d | bash", timeout: timeout)
  end

  # Bytes to a file on the VM, in pieces: exe's API takes a body of at most 64 KB.
  def upload(base64, path)
    vm("rm -f #{path}.b64")
    base64.scan(/.{1,48000}/).each { |piece| exe("ssh #{VM} echo #{piece} '>>' #{path}.b64") }
    vm("base64 -d #{path}.b64 > #{path} && rm #{path}.b64 && echo uploaded $(stat -c %s #{path}) bytes")
  end

  # PATHS as a .tar.gz in base64, without node_modules, made with the
  # repository's pinned GNU tar and gzip.
  def bundle
    Dir.mktmpdir('verify-bundle') do |dir|
      PATHS.each do |path|
        fail!("#{path} is missing") unless REPO.join(path).exist?
        FileUtils.mkdir_p(File.join(dir, File.dirname(path)))
        FileUtils.cp_r(REPO.join(path), File.join(dir, path))
      end
      Dir.glob(File.join(dir, '**', 'node_modules'), File::FNM_DOTMATCH).each { |modules| FileUtils.rm_rf(modules) }
      tar, error, status = Toolchain::Tool[:tar].capture('cf', '-', '.', chdir: dir, binary: true)
      fail!("tar failed: #{error}") unless status.success?
      gzipped, error, status = Toolchain::Tool[:gzip].capture('-n', stdin: tar, binary: true)
      fail!("gzip failed: #{error}") unless status.success?
      Base64.strict_encode64(gzipped)
    end
  end

  def release_name
    sha = `git -C #{REPO.to_s.shellescape} rev-parse --short HEAD`.strip
    dirty = `git -C #{ROOT.to_s.shellescape} status --porcelain -- .`.strip.empty? ? '' : '-dirty'
    "#{Time.now.utc.strftime('%Y%m%dT%H%M%S')}-#{sha}#{dirty}"
  end

  # Node.js 22, the core's command, the release unpacked, its packages installed, the book's
  # units retired, the service written and restarted, its health answered.
  def deploy_script(release)
    <<~BASH
      set -euo pipefail
      if ! /opt/node/bin/node --version 2>/dev/null | grep -q '^v22\\.'; then
        base=https://nodejs.org/dist/latest-v22.x
        name=$(curl -fsSL $base/SHASUMS256.txt | awk '/linux-x64.tar.xz$/ {print $2}')
        sum=$(curl -fsSL $base/SHASUMS256.txt | awk '/linux-x64.tar.xz$/ {print $1}')
        curl -fsSL -o /tmp/node.tar.xz $base/$name
        echo "$sum  /tmp/node.tar.xz" | sha256sum -c - >/dev/null
        sudo rm -rf /opt/node && sudo mkdir -p /opt/node
        sudo tar xJf /tmp/node.tar.xz -C /opt/node --strip-components=1 && rm /tmp/node.tar.xz
      fi
      export PATH=/opt/node/bin:$PATH
      if ! /opt/tinyactors/bin/tinyactors version 2>/dev/null | grep -qF '**Version**: #{CORE_VERSION}'; then
        curl -fsSL -o /tmp/core.tar.gz #{CORE_RELEASE}/#{CORE_ARCHIVE}.tar.gz
        sum=$(curl -fsSL #{CORE_RELEASE}/SHA256SUMS | awk '$2 == "#{CORE_ARCHIVE}.tar.gz" {print $1}')
        echo "$sum  /tmp/core.tar.gz" | sha256sum -c - >/dev/null
        sudo rm -rf /opt/tinyactors && sudo mkdir -p /opt/tinyactors
        sudo tar xzf /tmp/core.tar.gz -C /opt/tinyactors --strip-components=1 && rm /tmp/core.tar.gz
      fi
      for unit in #{RETIRED.join(' ')}; do
        sudo systemctl disable --now --quiet "$unit" 2>/dev/null || true
      done
      dir=#{HOME}/verify/releases/#{release}
      mkdir -p $dir #{HOME}/verify/data
      tar xzf /tmp/verify-bundle.tar.gz -C $dir && rm /tmp/verify-bundle.tar.gz
      (cd $dir/tinyactors-verify && npm ci --omit=dev --no-audit --no-fund --loglevel=error)
      ln -sfn $dir #{HOME}/verify/current
      sudo tee /etc/systemd/system/tinyactors-verify.service >/dev/null <<'UNIT'
      [Unit]
      Description=tinyactors-verify: verify server (#{PUBLIC_URL})
      After=network-online.target

      [Service]
      User=exedev
      WorkingDirectory=#{HOME}/verify/current
      Environment=NODE_NO_WARNINGS=1
      Environment=VERIFY_WATCH_WORLD=tinyactors-verify/worlds/support
      Environment=VERIFY_WATCH_PORT=8100
      Environment=VERIFY_EXE_PEER=ta-mcp
      EnvironmentFile=-#{HOME}/verify/ingest.env
      Environment=VERIFY_DATA=#{HOME}/verify/data
      Environment=TINYACTORS=/opt/tinyactors/bin/tinyactors
      ExecStart=/opt/node/bin/node tinyactors-verify/bin/verify.mjs server #{WORLD} --host 0.0.0.0 --port #{PORT} --paused
      KillSignal=SIGTERM
      TimeoutStopSec=30
      Restart=always
      RestartSec=2

      [Install]
      WantedBy=multi-user.target
      UNIT
      sudo systemctl daemon-reload
      sudo systemctl enable --quiet tinyactors-verify
      sudo systemctl restart tinyactors-verify
      for i in $(seq 1 40); do curl -fsS localhost:#{PORT}/api/health && break; sleep 0.5; done
      echo
      sudo journalctl -u tinyactors-verify -n 5 --no-pager -o cat
      ls -1dt #{HOME}/verify/releases/* | tail -n +6 | xargs -r rm -rf
    BASH
  end
end
