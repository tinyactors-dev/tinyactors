# frozen_string_literal: true

require 'base64'
require 'fileutils'
require 'json'
require 'net/http'
require 'pathname'
require 'shellwords'
require 'tmpdir'
require_relative 'toolchain'

# Continuous soak host (ta-soak on exe.dev): builds the portable x86_64-linux
# @tinyactors/node addon and @tinyactors/wasm module, packs tools/soak/ with
# them, and runs tools/soak/server.mjs under systemd behind exe's private
# HTTPS proxy on port 8000. `soak:deploy` builds here and uploads over exe's
# HTTP API; on the VM, ta-soak-update.timer runs tools/soak/update.mjs, which
# builds origin/main in ~/soak/src and installs it with `soak:install`.
module Soak
  REPO = Pathname.new(__dir__).join('../..').expand_path
  TOOLS = REPO.join('tools/soak')
  NAPI = REPO.join('tinyactors-napi')
  CHARTS = REPO.join('tinyactors-core/tools/torture/scenarios/soak/charts')
  DESIGN_ASSETS = REPO.join('.agents/skills/tinyactors-design/assets')
  VM = 'ta-soak'
  HOME = '/home/exedev'
  SRC = "#{HOME}/soak/src"
  # The published packages of the release stream (tools/soak/update.mjs).
  RELEASE_PACKAGES = "#{HOME}/soak/published/current"
  # The public watch page's feed (tools/soak/lib/publish.mjs): where to push
  # and the key, written by `soak:watch-key`; the presence server keeps the
  # same key in PRESENCE_WATCH_ENV.
  WATCH_ENV = "#{HOME}/soak/watch.env"
  WATCH_URL = 'https://ants.www.tinyactors.dev/soak/push'
  PRESENCE_VM = 'ta-presence'
  PRESENCE_WATCH_ENV = "#{HOME}/presence/soak.env"
  PORT = 8000
  REPOSITORY = 'https://github.com/tinyactors-dev/tinyactors.git'

  BRAND_FILES = %w[
    logo-mark.svg
    brand/favicon/favicon.svg
    fonts/Newsreader-400.woff2
    fonts/Newsreader-400-italic.woff2
    fonts/IBMPlexSans-400.woff2
    fonts/IBMPlexSans-500.woff2
    fonts/IBMPlexSans-600.woff2
    fonts/IBMPlexMono-400.woff2
    fonts/IBMPlexMono-500.woff2
    fonts/IBMPlexMono-600.woff2
  ].freeze

  module_function

  def fail!(message)
    abort "soak: #{message}"
  end

  def secrets!
    return if ENV['EXE_API_KEY'].to_s != ''
    if ENV['SOAK_UNDER_FNOX'].nil? && system('sh', '-c', 'command -v fnox', out: File::NULL)
      exec({ 'SOAK_UNDER_FNOX' => '1' }, 'fnox', 'exec', '--', $PROGRAM_NAME, *ARGV)
    end
    fail!('EXE_API_KEY is not set (fnox exec -- mise run ...)')
  end

  def exe(command, timeout: 300)
    uri = URI('https://exe.dev/exec')
    request = Net::HTTP::Post.new(uri, 'Authorization' => "Bearer #{ENV.fetch('EXE_API_KEY')}")
    request.body = command
    response = Net::HTTP.start(uri.host, uri.port, use_ssl: true, read_timeout: timeout) { |http| http.request(request) }
    fail!("exe: #{response.code} #{response.body[0, 300]}") unless response.is_a?(Net::HTTPSuccess)
    response.body
  end

  def vm(script, timeout: 300, on: VM)
    exe("ssh #{on} echo #{Base64.strict_encode64(script)} | base64 -d | bash", timeout: timeout)
  end

  def upload(base64, remote_path)
    vm("rm -f #{remote_path}.b64")
    base64.scan(/.{1,48000}/).each { |piece| exe("ssh #{VM} echo #{piece} '>>' #{remote_path}.b64") }
    vm("base64 -d #{remote_path}.b64 > #{remote_path} && rm #{remote_path}.b64 && echo uploaded $(stat -c %s #{remote_path}) bytes")
  end

  def build_artifacts!
    system('mise', 'run', '//tinyactors-core:amalgamate', '--', '--out', NAPI.join('build/core').to_s,
           chdir: REPO.to_s) or fail!('amalgamate failed')
    system('mise', 'run', '//tinyactors-napi:wasm:build', chdir: REPO.to_s) or fail!('wasm:build failed')
    require NAPI.join('mise/pack').to_s
    addon = NodeAPI::Pack.build('x86_64-linux')
    wasm = NAPI.join('wasm/tinyactors.wasm')
    fail!("missing wasm module #{wasm}") unless wasm.exist?
    [addon, wasm]
  end

  def git_sha
    `git -C #{REPO.to_s.shellescape} rev-parse --short HEAD`.strip
  end

  def release_name
    dirty = `git -C #{REPO.to_s.shellescape} status --porcelain -- tools/soak tinyactors-core tinyactors-napi`.strip.empty? ? '' : '-dirty'
    "#{Time.now.utc.strftime('%Y%m%dT%H%M%S')}-#{git_sha}#{dirty}"
  end

  def bundle(addon, wasm)
    Dir.mktmpdir('soak-bundle') do |dir|
      soak_dir = File.join(dir, 'tools/soak')
      charts_dir = File.join(soak_dir, 'charts')
      assets_dir = File.join(soak_dir, 'assets')
      napi_dir = File.join(dir, 'tinyactors-napi')
      FileUtils.mkdir_p([charts_dir, assets_dir, File.join(napi_dir, 'build'), File.join(napi_dir, 'wasm')])

      %w[run-js.mjs server.mjs update.mjs].each do |file|
        FileUtils.cp(TOOLS.join(file), File.join(soak_dir, file))
      end
      FileUtils.cp_r(TOOLS.join('lib'), File.join(soak_dir, 'lib'))
      FileUtils.cp_r(TOOLS.join('web'), File.join(soak_dir, 'web'))
      File.write(File.join(soak_dir, 'RELEASE_SHA'), "#{git_sha}\n")
      %w[order.scxml probe.scxml].each do |file|
        FileUtils.cp(CHARTS.join(file), File.join(charts_dir, file))
      end
      Dir.glob(TOOLS.join('charts/*.scxml').to_s).each do |file|
        FileUtils.cp(file, File.join(charts_dir, File.basename(file)))
      end
      BRAND_FILES.each do |rel|
        target = File.join(assets_dir, rel)
        FileUtils.mkdir_p(File.dirname(target))
        FileUtils.cp(DESIGN_ASSETS.join(rel), target)
      end

      FileUtils.cp(NAPI.join('package.json'), File.join(napi_dir, 'package.json'))
      FileUtils.cp(NAPI.join('index.mjs'), File.join(napi_dir, 'index.mjs'))
      FileUtils.cp_r(NAPI.join('lib'), File.join(napi_dir, 'lib'))
      FileUtils.cp(addon, File.join(napi_dir, 'build/tinyactors.node'))

      FileUtils.cp(NAPI.join('wasm/index.mjs'), File.join(napi_dir, 'wasm/index.mjs'))
      FileUtils.cp_r(NAPI.join('wasm/lib'), File.join(napi_dir, 'wasm/lib'))
      FileUtils.cp(wasm, File.join(napi_dir, 'wasm/tinyactors.wasm'))

      tar, error, status = Toolchain::Tool[:tar].capture('cf', '-', '.', chdir: dir, binary: true)
      fail!("tar failed: #{error}") unless status.success?
      gzipped, error, status = Toolchain::Tool[:gzip].capture('-n', stdin: tar, binary: true)
      fail!("gzip failed: #{error}") unless status.success?
      gzipped
    end
  end

  # Installs the release from the bundle at `bundle` on the VM, keeping the
  # run history in ~/soak/data. The previous release stays current
  # unless the new one unpacks and its server answers its health check.
  def deploy_script(release, bundle, duration: 300, interval: 1800)
    <<~BASH
      set -euo pipefail
      mkdir -p #{HOME}/soak
      exec 9>#{HOME}/soak/.deploy.lock
      flock 9
      if ! /opt/node/bin/node --version 2>/dev/null | grep -q '^v22\\.'; then
        base=https://nodejs.org/dist/latest-v22.x
        name=$(curl -fsSL $base/SHASUMS256.txt | awk '/linux-x64.tar.xz$/ {print $2}')
        sum=$(curl -fsSL $base/SHASUMS256.txt | awk '/linux-x64.tar.xz$/ {print $1}')
        curl -fsSL -o /tmp/node.tar.xz $base/$name
        echo "$sum  /tmp/node.tar.xz" | sha256sum -c - >/dev/null
        sudo rm -rf /opt/node && sudo mkdir -p /opt/node
        sudo tar xJf /tmp/node.tar.xz -C /opt/node --strip-components=1 && rm /tmp/node.tar.xz
      fi
      if [ ! -x #{HOME}/.local/bin/mise ]; then curl -fsSL https://mise.run | sh >/dev/null; fi
      if [ ! -d #{SRC}/.git ]; then git clone --quiet #{REPOSITORY} #{SRC}; fi
      dir=#{HOME}/soak/releases/#{release}
      mkdir -p $dir #{HOME}/soak/data
      tar xzf #{bundle} -C $dir
      rm -f #{bundle}
      previous=$(readlink #{HOME}/soak/current || true)
      ln -sfn $dir #{HOME}/soak/current
      sudo tee /etc/systemd/system/ta-soak.service >/dev/null <<'UNIT'
      [Unit]
      Description=tinyactors scheduled soak runner and fuel-gauge dashboard
      After=network-online.target

      [Service]
      User=exedev
      WorkingDirectory=#{HOME}/soak/current
      Environment=PORT=#{PORT}
      Environment=SOAK_DATA_DIR=#{HOME}/soak/data
      Environment=SOAK_RELEASE_DIR=#{RELEASE_PACKAGES}
      EnvironmentFile=-#{WATCH_ENV}
      Environment=SOAK_DURATION=#{duration}
      Environment=SOAK_INTERVAL=#{interval}
      ExecStart=/opt/node/bin/node tools/soak/server.mjs
      Restart=always
      RestartSec=3

      [Install]
      WantedBy=multi-user.target
      UNIT
      sudo tee /etc/systemd/system/ta-soak-update.service >/dev/null <<'UNIT'
      [Unit]
      Description=Build and install origin/main on ta-soak when it changes the soak build
      After=network-online.target ta-soak.service

      [Service]
      Type=oneshot
      User=exedev
      Nice=10
      TimeoutStartSec=45min
      Environment=PORT=#{PORT}
      Environment=SOAK_DATA_DIR=#{HOME}/soak/data
      Environment=SOAK_RELEASE_DIR=#{RELEASE_PACKAGES}
      Environment=MISE_YES=1
      Environment=MISE_TRUSTED_CONFIG_PATHS=#{SRC}
      ExecStart=/opt/node/bin/node #{HOME}/soak/current/tools/soak/update.mjs
      UNIT
      sudo tee /etc/systemd/system/ta-soak-update.timer >/dev/null <<'UNIT'
      [Unit]
      Description=Check origin/main for ta-soak every ten minutes

      [Timer]
      OnCalendar=*:0/10
      RandomizedDelaySec=60

      [Install]
      WantedBy=timers.target
      UNIT
      sudo systemctl daemon-reload
      sudo systemctl enable --quiet ta-soak
      sudo systemctl enable --quiet --now ta-soak-update.timer
      sudo systemctl restart ta-soak
      healthy() { for i in $(seq 1 20); do curl -fsS localhost:#{PORT}/health && return; sleep 0.5; done; return 1; }
      if ! healthy; then
        echo "soak: #{release} did not answer its health check; back to ${previous:-nothing}"
        if [ -n "$previous" ]; then ln -sfn "$previous" #{HOME}/soak/current; sudo systemctl restart ta-soak; fi
        exit 1
      fi
      echo
      ls -1dt #{HOME}/soak/releases/* | tail -n +6 | xargs -r rm -rf
    BASH
  end
end
