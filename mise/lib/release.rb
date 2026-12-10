# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'open3'
require 'pathname'
require 'tmpdir'

# What every project's release task shares (docs/adr/0001-packaging-and-releases.md):
# the checks before a release, versions and tags, release notes from the
# Conventional Commits, SHA256SUMS, the npm and PyPI credentials and the GitHub
# release. A project's task says what to build and publish; this module
# knows nothing about any one project.
#
# Development happens in this repository, which keeps every release's tag
# (`tinyxml/v0.2.0`). A project's GitHub releases are in a repository of
# its own, named after its directory (tinyactors-dev/tinyxml), which holds
# one snapshot commit of the directory per release, tagged `v0.2.0`
# (docs/adr/0016-a-release-repository-per-component.md).
module Release
  REPO = Pathname.new(__dir__).join('../..').expand_path

  # The GitHub organization of this repository and of the release
  # repositories.
  ORG = 'tinyactors-dev'
  MONOREPO = "#{ORG}/tinyactors"

  # The commit author's trailer on every commit a release makes.
  TRAILER = 'Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>'

  module_function

  def fail!(message)
    abort "release: #{message}"
  end

  # Runs `command`, streaming its output; fails the release when it fails.
  # A URL's credentials are left out of what is printed.
  def run(*command, chdir: REPO, env: {})
    shown = redact(command.join(' '))
    puts "$ #{shown}"
    pid = Process.spawn(env, *command, chdir: chdir.to_s)
    _pid, status = Process.wait2(pid)
    fail!("#{shown} failed") unless status.success?
  end

  # `text` without the user and password of any URL in it
  # (`https://x-access-token:...@github.com/...`).
  def redact(text) = text.gsub(%r{(\w+://)[^/@\s]+@}, '\1')

  # `git` in the repository; answers stdout, or nil when git fails.
  def git(*args)
    out, status = Open3.capture2('git', *args, chdir: REPO.to_s, err: File::NULL)
    status.success? ? out : nil
  end

  # A version is MAJOR.MINOR.PATCH, with an optional -prerelease.
  VERSION = /\A(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-([0-9A-Za-z.-]+))?\z/

  def parse_version(text)
    match = VERSION.match(text.to_s) or fail!("#{text.inspect} is not a version (MAJOR.MINOR.PATCH)")
    [match[1].to_i, match[2].to_i, match[3].to_i, match[4]]
  end

  # Semver precedence: a prerelease sorts before its release, and two
  # prereleases compare identifier by identifier, numbers as numbers and
  # before words, a shorter list first when the rest is equal (semver 11.4),
  # so dev.20261205.1038 is above dev.20261205.961.
  def compare_versions(a, b)
    a = parse_version(a)
    b = parse_version(b)
    numbers = a.first(3) <=> b.first(3)
    return numbers unless numbers.zero?
    return 0 if a[3] == b[3]
    return 1 if a[3].nil?
    return -1 if b[3].nil?

    prerelease_identifiers(a[3]) <=> prerelease_identifiers(b[3])
  end

  def prerelease_identifiers(text)
    text.split('.').map { |part| part.match?(/\A\d+\z/) ? [0, part.to_i, ''] : [1, 0, part] }
  end

  # The versions of the tags `<prefix>v<version>`, oldest first.
  def released_versions(prefix)
    (git('tag', '--list', "#{prefix}v*") || '').lines.map { |tag| tag.strip.delete_prefix("#{prefix}v") }
                                                 .select { |version| VERSION.match?(version) }
                                                 .sort { |a, b| compare_versions(a, b) }
  end

  # The development version of HEAD (ADR 0001, decision 15):
  # <next minor>-dev.<YYYYMMDD>.<N>.g<sha>, where the date is HEAD's commit
  # date in UTC and N counts the commits since the last `prefix` release
  # (all commits before the first). Semver compares prerelease identifiers
  # left to right and numeric ones as numbers, so on linear main a later
  # commit always sorts after an earlier one: the date first, then N. The
  # sha only names the commit; the `g` keeps an all-digit sha with a leading
  # zero from being an invalid numeric identifier. The same commit always
  # gets the same version.
  def dev_version(prefix)
    latest = released_versions(prefix).last
    major, minor, = latest ? parse_version(latest) : [0, 0, 0]
    range = latest ? "#{prefix}v#{latest}..HEAD" : 'HEAD'
    count = git('rev-list', '--count', range).to_s.strip
    date = with_utc { git('show', '-s', '--format=%cd', '--date=format-local:%Y%m%d', 'HEAD') }.to_s.strip
    sha = git('rev-parse', '--short=7', 'HEAD').to_s.strip
    fail!('cannot describe HEAD for a development version') if [count, date, sha].any?(&:empty?)

    "#{major}.#{minor + 1}.0-dev.#{date}.#{count}.g#{sha}"
  end

  def with_utc
    zone = ENV['TZ']
    ENV['TZ'] = 'UTC'
    yield
  ensure
    zone.nil? ? ENV.delete('TZ') : ENV['TZ'] = zone
  end

  # The tree is clean, on main, and in step with origin/main. With `scope`
  # (directories relative to the repository), only changes inside it count:
  # other sessions share the working tree (AGENTS.md), a release builds only
  # from its own directories, and its commit stages only the files it
  # versions, so an edit elsewhere can neither reach the release nor be
  # committed by it.
  def check_tree!(scope: nil)
    git('fetch', '--quiet', '--tags', 'origin') or fail!('git fetch origin failed')
    status = git('status', '--porcelain') or fail!('git status failed')
    if scope
      status = status.lines.select do |line|
        scope.any? { |dir| line[3..].start_with?("#{dir.chomp('/')}/") }
      end.join
    end
    fail!("the working tree is not clean:\n#{status}") unless status.empty?
    branch = git('rev-parse', '--abbrev-ref', 'HEAD').to_s.strip
    fail!("on #{branch}, not main") unless branch == 'main'
    head = git('rev-parse', 'HEAD').to_s.strip
    upstream = git('rev-parse', 'origin/main').to_s.strip
    fail!('main is not in step with origin/main; pull or push first') unless head == upstream
  end

  # `version` is new, higher than every earlier release, and its tag is free
  # here and on origin.
  def check_version!(prefix, version)
    parse_version(version)
    tag = "#{prefix}v#{version}"
    latest = released_versions(prefix).last
    if latest && compare_versions(version, latest) <= 0
      fail!("#{version} is not higher than the last release, #{latest}")
    end
    fail!("the tag #{tag} exists") if git('rev-parse', '--quiet', '--verify', "refs/tags/#{tag}")
    remote = git('ls-remote', '--tags', 'origin', "refs/tags/#{tag}") or fail!('git ls-remote origin failed')
    fail!("the tag #{tag} exists on origin") unless remote.strip.empty?
    tag
  end

  # Release notes: the project's section of CHANGELOG.md for `version`
  # (docs/adr/0002-changelogs.md). The release stops unless the section
  # passes `mise run changelog:check`: an agent writes its summary from the
  # evidence `changelog:draft` prints, and the release-changelog skill
  # (.agents/skills/release-changelog) is how it gets there.
  def notes(prefix:, version:, title:)
    component, repo = check_changelog!(prefix: prefix, version: version)
    section = Changelog::Document.section(Changelog::Check.changelog_text(repo, component), version)
    "# #{title}\n\n#{Changelog::Document.release_body(section)}"
  end

  # Fails the release unless the project's CHANGELOG.md has a section for
  # `version` that passes `changelog:check`. A release task calls it in its
  # check stage, before it builds anything; `notes` calls it again.
  def check_changelog!(prefix:, version:)
    require 'changelog' # changelog/repo.rb requires this file
    component = Changelog.component(prefix)
    repo = Changelog::Repo.new(REPO)
    problems = Changelog::Check.problems(repo, component, version)
    unless problems.empty?
      fail!("#{component.changelog_path} is not fit to release #{version}:\n  #{problems.join("\n  ")}\n" \
            "Write it with the release-changelog skill; `mise run changelog:check #{component.name} #{version}` repeats this check.")
    end
    [component, repo]
  end

  # Writes SHA256SUMS for `files` into `out`, one "<sha256>  <name>" per file.
  def write_sha256sums(files, out)
    lines = files.sort_by { |file| File.basename(file) }
                 .map { |file| "#{Digest::SHA256.file(file).hexdigest}  #{File.basename(file)}" }
    File.write(out, "#{lines.join("\n")}\n")
    out
  end

  # Where npm's token comes from, as [command prefix, variable name]:
  # fnox's NPM_TOKEN where fnox has one (a maintainer's machine), else the
  # environment's NPM_TOKEN or NPM_API_TOKEN (a cloud session whose
  # environment holds it), as pypi_secrets does for PyPI. The shell only
  # tests the variables; the value is never read here. Nil for the name
  # when there is none.
  def npm_secrets
    @npm_secrets ||=
      if system('fnox', 'exec', '--', 'sh', '-c', 'test -n "$NPM_TOKEN"', out: File::NULL, err: File::NULL)
        [%w[fnox exec --], 'NPM_TOKEN']
      else
        name = %w[NPM_TOKEN NPM_API_TOKEN].find do |variable|
          system('sh', '-c', "test -n \"$#{variable}\"", out: File::NULL, err: File::NULL)
        end
        [[], name]
      end
  end

  # Whether npm has a token, from fnox or the environment.
  def npm_token? = !npm_secrets[1].nil?

  # Yields an npm userconfig outside the tree that names the token by
  # reference, `${NPM_TOKEN}` (or `${NPM_API_TOKEN}`), which npm expands
  # from its environment. The file never holds the token, and is deleted
  # afterwards.
  def with_npm_userconfig
    Dir.mktmpdir('release-npmrc') do |dir|
      path = File.join(dir, 'npmrc')
      File.write(path, "//registry.npmjs.org/:_authToken=${#{npm_secrets[1]}}\n")
      yield path
    end
  end

  # Whether the registry has `name@version`: false for a 404, which includes
  # a package that was never published.
  def npm_published?(name, version)
    out, err, status = Open3.capture3('npm', 'view', "#{name}@#{version}", 'version')
    return !out.strip.empty? if status.success?
    return false if err.include?('E404')

    fail!("npm view #{name}@#{version} failed:\n#{err}")
  end

  # npm's version that publishes staged (`npm stage publish`): a staged
  # version is public only once the maintainer approves it on npmjs.com with
  # 2FA, so the release's token needs no 2FA bypass, which npm restricts
  # (direct publishing with such tokens, from January 2027). Node 22 ships
  # npm 10, which has no `stage`.
  NPM_STAGE_VERSION = '12.2.3'

  # Publishes the tarballs in order. On a failure it stops and prints what
  # was published and what is left: npm cannot unpublish freely, so nothing
  # is retried.
  # Publishes `tarballs` in order, under `dist_tag`, and stops at the first
  # failure. Answers the tarballs published, and the one that failed (nil
  # when all went), so the caller can undo its commit and tag when nothing
  # was published.
  # A failure is never retried: npm cannot unpublish freely.
  def npm_publish!(tarballs, dist_tag: 'latest')
    published = []
    with_npm_userconfig do |userconfig|
      tarballs.each do |tarball|
        command = [*npm_secrets[0], 'npx', '--yes', "npm@#{NPM_STAGE_VERSION}", 'stage', 'publish', tarball.to_s,
                   '--access', 'public', '--tag', dist_tag, '--userconfig', userconfig]
        puts "$ npm stage publish #{File.basename(tarball)} --access public --tag #{dist_tag}"
        return [published, tarball] unless system(*command, chdir: REPO.to_s)

        published << tarball
      end
    end
    [published, nil]
  end

  # Whether the registry accepts NPM_TOKEN (`npm whoami`). It cannot tell
  # whether a publish will ask for a one-time password: a token for
  # releases must bypass two-factor authentication (ADR 0001).
  def npm_authenticated?
    with_npm_userconfig do |userconfig|
      system(*npm_secrets[0], 'npm', 'whoami', '--userconfig', userconfig, out: File::NULL, err: File::NULL)
    end
  end

  # How a command gets PYPI_TOKEN: through fnox where it is installed (a
  # maintainer's machine), else from the environment as it is (a cloud
  # session whose environment holds it). Either way only the shell that
  # runs the command sees it.
  def pypi_secrets
    system('sh', '-c', 'command -v fnox', out: File::NULL) ? %w[fnox exec --] : []
  end

  # Whether PYPI_TOKEN is set and not empty (ADR 0001, decision 24), tested
  # by the shell, never read here.
  def pypi_token?
    system(*pypi_secrets, 'sh', '-c', 'test -n "$PYPI_TOKEN"', out: File::NULL, err: File::NULL)
  end

  # Whether PyPI has `name` at `version`: false for a 404, which includes a
  # project that was never published.
  def pypi_published?(name, version)
    require 'net/http'
    response = Net::HTTP.get_response(URI("https://pypi.org/pypi/#{name}/#{version}/json"))
    return true if response.is_a?(Net::HTTPSuccess)
    return false if response.code == '404'

    fail!("PyPI answered #{response.code} for #{name} #{version}")
  end

  # Uploads `files` to PyPI with `uv` (a path), the token passed from
  # PYPI_TOKEN (pypi_secrets) to uv's UV_PUBLISH_TOKEN inside the shell, so it never
  # reaches this process, a file or a command line. --check-url skips the
  # files PyPI has already, so a publish that stopped half way runs again.
  # Answers whether it succeeded; PyPI never takes a file name back, so a
  # failure is not undone.
  def pypi_publish!(uv, files)
    puts "$ uv publish #{files.map { |file| File.basename(file) }.join(' ')}"
    script = 'UV_PUBLISH_TOKEN="$PYPI_TOKEN" exec "$0" publish --check-url https://pypi.org/simple/ "$@"'
    system(*pypi_secrets, 'sh', '-c', script, uv.to_s, *files.map(&:to_s), chdir: REPO.to_s)
  end

  # Undoes commit_and_tag! when nothing was published: deletes the tag and
  # drops the release commit, which only HEAD may be.
  def undo_commit_and_tag!(subject:, tag:)
    fail!("HEAD is not #{subject.inspect}; not undoing it") unless git('log', '-1', '--format=%s')&.strip == subject

    run('git', 'tag', '--delete', tag)
    run('git', 'reset', '--quiet', '--hard', 'HEAD~1')
  end

  # Commits `paths` as `subject` and tags the commit, annotated with `notes`.
  # The notes are committed too, as the project's RELEASE_NOTES.md: where
  # tags cannot be pushed (a cloud session, branches_only?), the workflows
  # tag the release from that file, here and in the release repository.
  def commit_and_tag!(paths:, subject:, tag:, notes_file:)
    directory, = split_tag(tag)
    release_notes = REPO.join(directory, 'RELEASE_NOTES.md')
    FileUtils.cp(notes_file.to_s, release_notes)
    run('git', 'add', '--', *paths.map(&:to_s), release_notes.to_s)
    run('git', 'commit', '--quiet', '-m', subject, '-m', TRAILER)
    run('git', 'tag', '--annotate', '--cleanup=verbatim', tag, '--file', notes_file.to_s)
  end

  # Whether origin has `tag`, so a release whose push went through is not
  # undone: nil when origin cannot be asked.
  def pushed?(tag)
    remote = git('ls-remote', '--tags', 'origin', "refs/tags/#{tag}") or return nil
    !remote.strip.empty?
  end

  # Whether this session's git pushes branches only: a Claude Code cloud
  # session, whose git proxy refuses tags and GitHub's API refuses writes.
  # There the release pushes branches, and GitHub workflows make the tags
  # and the GitHub release: .github/workflows/release-tags.yml here, and
  # the release repository's own (<directory>/.github/workflows/release.yml),
  # which its snapshot carries (snapshot_tree).
  def branches_only? = ENV['CLAUDE_CODE_REMOTE'] == 'true'

  # The release workflow a snapshot carries when its directory has none of
  # its own (tinyactors-napi's reads its packages from npm): it tags the
  # snapshot and makes the GitHub release from the files a cloud session's
  # release pushed to the branch release-assets/v<version> (push_assets!).
  SHARED_WORKFLOW = 'mise/release-repository/release.yml'
  WORKFLOW = '.github/workflows/release.yml'

  # The snapshot's tree for `tree`, the directory at the release commit
  # `commit`: `tree` itself when it has a release workflow, else `tree`
  # with SHARED_WORKFLOW as it was at `commit` (none before that file
  # existed, so a mirror of an earlier release holds the directory alone).
  # Answers the tree and whether it carries the shared workflow.
  def snapshot_tree(tree, commit)
    return [tree, false] if object?("#{tree}:#{WORKFLOW}")

    blob = git('rev-parse', '--verify', '--quiet', "#{commit}:#{SHARED_WORKFLOW}").to_s.strip
    return [tree, false] if blob.empty?

    github = subtree(tree, '.github')
    workflows = with_entry(github && subtree(github, 'workflows'), 'release.yml', "100644 blob #{blob}")
    github = with_entry(github, 'workflows', "040000 tree #{workflows}")
    [with_entry(tree, '.github', "040000 tree #{github}"), true]
  end

  def object?(name) = !git('rev-parse', '--verify', '--quiet', name).to_s.strip.empty?

  # The tree `name` in `tree`, or nil.
  def subtree(tree, name)
    sha = git('rev-parse', '--verify', '--quiet', "#{tree}:#{name}").to_s.strip
    sha.empty? ? nil : sha
  end

  # `tree` (none: an empty one) with its entry `name` set to `entry`
  # ("<mode> <type> <sha>"), written with git mktree.
  def with_entry(tree, name, entry)
    lines = tree ? git('ls-tree', tree).to_s.lines.map(&:chomp).reject { |line| line.split("\t", 2)[1] == name } : []
    mktree([*lines, "#{entry}\t#{name}"])
  end

  def mktree(lines)
    out, status = Open3.capture2('git', 'mktree', stdin_data: lines.map { |line| "#{line}\n" }.join, chdir: REPO.to_s)
    fail!('git mktree failed') unless status.success?
    out.strip
  end

  # `tree` (none: an empty one) with the entry at `path` (a/b/c) set to
  # `entry`, making the trees on the way.
  def with_path(tree, path, entry)
    name, rest = path.split('/', 2)
    return with_entry(tree, name, entry) unless rest

    with_entry(tree, name, "040000 tree #{with_path(tree && subtree(tree, name), rest, entry)}")
  end

  # How a snapshot stands alone in its release repository: the rules
  # (which directories have a release repository, which monorepo files a
  # snapshot carries, the README's notice), their schema, and the query
  # that applies them to the snapshot's Markdown.
  MIRROR = REPO.join('mise/release-repository/mirror.xml')
  MIRROR_SCHEMA = REPO.join('mise/release-repository/mirror.xsd')
  MIRROR_QUERY = REPO.join('mise/release-repository/snapshot.xq')

  # The snapshot's tree for `tree`, the directory `source` at the commit
  # `commit`, released as `directory` (its release repository's name) and
  # `tag` ('' for a development build): its Markdown links that leave the
  # directory point where mirror.xml says (a file the snapshot carries, a
  # component's release repository, or the monorepo at `commit`), the
  # files mirror.xml copies are added, and README.md has the notice under
  # its first heading. Fails, naming each one, when a relative link of the
  # snapshot names nothing in the monorepo at `commit`.
  def mirror_tree(tree:, commit:, directory:, source:, tag:)
    require 'toolchain'
    sxml = Toolchain::Tool[:sxml]
    out, err, status = sxml.capture('validate', "--schema=#{MIRROR_SCHEMA}", MIRROR.to_s)
    fail!("#{MIRROR.relative_path_from(REPO)} is not valid:\n#{out}#{err}") unless status.success?

    Dir.mktmpdir('release-mirror') do |tmp|
      tmp = Pathname.new(tmp)
      listing = lambda do |name, treeish|
        entries = git('ls-tree', '-r', '-t', '-z', '--format=%(objecttype) %(path)', treeish) or
          fail!("git ls-tree #{treeish} failed")
        tmp.join(name).tap { |file| file.write(entries.split("\0").map { |entry| "#{entry}\n" }.join) }
      end
      # The snapshot's Markdown files (not its links to elsewhere), by path.
      entries = git('ls-tree', '-r', '-z', '--format=%(objectmode) %(objectname) %(path)', tree) or
        fail!("git ls-tree #{tree} failed")
      modes = {}
      entries.split("\0").each do |entry|
        mode, sha, path = entry.split(' ', 3)
        next unless path.end_with?('.md') && %w[100644 100755].include?(mode)

        modes[path] = mode
        file = tmp.join('files', path)
        FileUtils.mkdir_p(file.dirname)
        file.binwrite(git('cat-file', 'blob', sha) || fail!("git cat-file #{sha} failed"))
      end
      FileUtils.mkdir_p(tmp.join('files'))

      params = { rules: MIRROR, files: tmp.join('files'), tree: listing.call('tree.txt', tree),
                 'monorepo-tree': listing.call('monorepo.txt', commit), directory: directory, source: source,
                 commit: commit, tag: tag, github: 'https://github.com', organization: ORG, monorepo: MONOREPO }
      out, err, status = sxml.capture('xquery', '--allow-file-access', '--method=text',
                                      *params.map { |key, value| "--param=#{key}=#{value}" }, MIRROR_QUERY.to_s)
      fail!("#{MIRROR_QUERY.relative_path_from(REPO)} failed:\n#{err}") unless status.success?

      results = out.lines.map { |line| line.chomp.split("\t") }.reject(&:empty?)
      broken = results.select { |kind,| kind == 'broken' }
      unless broken.empty?
        fail!("#{source}/ at #{commit[0, 12]} links to what is not in #{MONOREPO} there " \
              "(fix the link, or mark Markdown GitHub does not read <verbatim> in " \
              "#{MIRROR.relative_path_from(REPO)}):\n  " +
              broken.map { |_, file, link, why| "#{source}/#{file}: #{link} (#{why})" }.join("\n  "))
      end
      results.each do |kind, path, to|
        case kind
        when 'file'
          blob = git('hash-object', '-w', '--', tmp.join('files', path).to_s).to_s.strip
          fail!("git hash-object #{path} failed") if blob.empty?
          tree = with_path(tree, path, "#{modes.fetch(path, '100644')} blob #{blob}")
        when 'copy'
          mode, _type, blob = git('ls-tree', commit, '--', path).to_s.split("\t").first.to_s.split
          fail!("#{commit} has no file #{path} to copy") unless blob
          tree = with_path(tree, to, "#{mode} blob #{blob}")
        end
      end
      links = results.count { |kind,| kind == 'link' }
      puts "release: the snapshot of #{source}/ has #{links} links rewritten to stand alone, and the mirror notice"
    end
    tree
  end

  # Fails the release now, before anything is tagged or published, when
  # the snapshot of `directory` at HEAD would carry a link to nothing
  # (mirror_tree). A release task calls it in its check stage.
  def check_snapshot!(directory)
    commit = git('rev-parse', 'HEAD').to_s.strip
    tree = git('rev-parse', '--verify', '--quiet', "#{commit}:#{directory}").to_s.strip
    fail!("HEAD has no directory #{directory}/") if tree.empty?

    mirror_tree(tree: tree, commit: commit, directory: directory, source: directory, tag: '')
  end

  # Pushes `assets` to `url` as the branch release-assets/<release_tag>:
  # one commit whose tree holds the files by their names, which the shared
  # release workflow makes the GitHub release from, then deletes.
  def push_assets!(url, release_tag, assets)
    lines = assets.map do |file|
      blob = git('hash-object', '-w', '--', file.to_s).to_s.strip
      fail!("git hash-object #{file} failed") if blob.empty?
      "100644 blob #{blob}\t#{File.basename(file)}"
    end
    tree = mktree(lines)
    out, status = Open3.capture2('git', 'commit-tree', tree, '-m', "The files of #{release_tag}", chdir: REPO.to_s)
    fail!('git commit-tree of the release files failed') unless status.success?
    run('git', 'push', '--force', url, "#{out.strip}:refs/heads/release-assets/#{release_tag}")
  end

  # Pushes `tag` to origin, with main when the tag's commit is not on
  # origin's main yet, in one atomic push: both refs or neither. When it is
  # (a publish run again after another session pushed to main), only the
  # tag goes, so a local main that is behind is not pushed.
  def push_to_origin!(tag)
    git('fetch', '--quiet', 'origin', 'main') or fail!('git fetch origin main failed')
    if branches_only?
      unless system('git', 'merge-base', '--is-ancestor', "#{tag}^{commit}", 'origin/main', chdir: REPO.to_s)
        run('git', 'push', 'origin', "#{tag}^{commit}:refs/heads/main")
      end
      puts "release: #{tag} is tagged on origin by the workflow release-tags (.github/workflows/release-tags.yml)"
      return
    end
    if system('git', 'merge-base', '--is-ancestor', "#{tag}^{commit}", 'origin/main', chdir: REPO.to_s)
      run('git', 'push', 'origin', "refs/tags/#{tag}")
    else
      run('git', 'push', '--atomic', 'origin', 'main', "refs/tags/#{tag}")
    end
  end

  # Whether `repository` has the GitHub release `release_tag`. A draft,
  # which `gh release create` leaves when an upload fails, fails the
  # release: its files are not all there.
  def released?(repository, release_tag)
    # The list, not releases/tags/<tag>, which leaves drafts out.
    out, status = Open3.capture2('gh', 'api', '--paginate', "repos/#{repository}/releases",
                                 '--jq', ".[] | select(.tag_name == \"#{release_tag}\") | .draft")
    fail!("gh api repos/#{repository}/releases failed") unless status.success?
    return false if out.strip.empty?
    return true unless out.lines.map(&:strip).include?('true')

    fail!("#{repository}'s release #{release_tag} is a draft, left by a stopped upload; delete it " \
          "(gh release delete #{release_tag} --repo #{repository}) and run the publish again")
  end

  # A release tag of this repository, `<directory>/v<version>`, split into
  # its directory and version.
  def split_tag(tag)
    directory, version = tag.split(%r{/v(?=[^/]*\z)}, 2)
    fail!("#{tag.inspect} is not a release tag (<directory>/v<version>)") if version.nil? || directory.empty?
    parse_version(version)
    [directory, version]
  end

  # The repository that holds the GitHub releases of `directory`.
  def release_repository(directory) = "#{ORG}/#{directory}"

  # The git URL of `repository`, written as origin's is (HTTPS or SSH), so
  # it uses the same credentials.
  def repository_url(repository)
    origin = git('remote', 'get-url', 'origin').to_s.strip
    url = origin.sub(%r{#{Regexp.escape(MONOREPO)}(\.git)?/?\z}) { "#{repository}#{Regexp.last_match(1)}" }
    fail!("origin is #{origin.inspect}, not #{MONOREPO}") if url == origin

    url
  end

  # Creates `repository`, private like this one (ADR 0001, decision 13),
  # without issues or a wiki: those stay in this repository. Nothing when
  # it exists.
  def ensure_release_repository!(repository, directory)
    return if system('gh', 'api', "repos/#{repository}", '--silent', out: File::NULL, err: File::NULL)

    run('gh', 'repo', 'create', repository, '--private', '--disable-issues', '--disable-wiki',
        '--description', "Releases of #{directory}/ from #{MONOREPO}, where it is developed")
  end

  # The tags of the repository at `url`, as { name => commit }.
  def remote_tags(url)
    out = git('ls-remote', '--tags', url) or fail!("git ls-remote #{redact(url)} failed")
    out.lines.each_with_object({}) do |line, tags|
      sha, ref = line.split
      name = ref.delete_prefix('refs/tags/')
      peeled = name.end_with?('^{}')
      name = name.delete_suffix('^{}')
      tags[name] = sha if peeled || !tags.key?(name)
    end
  end

  # Pushes the snapshot of `tag` (`<directory>/v<version>`) to the
  # directory's release repository, creating it when it is missing: one
  # commit whose tree is the directory's tree at the tag, made to stand
  # alone (mirror_tree), and whose parent is the release repository's
  # main (none for the first), with the tagged commit's author, committer
  # and dates, pushed as main and tagged `v<version>`. Answers the repository and that tag.
  #
  # It can run again: when the release repository has the tag with the same
  # tree, nothing is pushed, and with another tree it fails. A version not
  # above the release repository's latest is refused, so its main only
  # moves forward.
  #
  # `source` is the directory the snapshot is taken from, when the project
  # lived elsewhere at that tag (tinyactors-napi/v0.2.0 in
  # tinyactors-core/bindings/node). Its tree is snapshot_tree's. In a cloud
  # session, `assets` go to the branch release-assets/v<version> before the
  # snapshot goes to main, for the shared workflow to release them.
  def push_snapshot!(tag, source: nil, assets: [])
    directory, version = split_tag(tag)
    source ||= directory
    commit = git('rev-parse', '--verify', '--quiet', "#{tag}^{commit}").to_s.strip
    fail!("there is no tag #{tag}") if commit.empty?
    tree = git('rev-parse', '--verify', '--quiet', "#{commit}:#{source}").to_s.strip
    fail!("#{tag} has no directory #{source}/ (where was the project then? --directory)") if tree.empty?
    tree = mirror_tree(tree: tree, commit: commit, directory: directory, source: source, tag: tag)

    publish_snapshot!(directory: directory, version: version, commit: commit, tree: tree, assets: assets,
                      message: "#{directory} #{version}\n\n#{source}/ at #{tag} in #{MONOREPO} (#{commit}).\n")
  end

  # Pushes a development build of `directory` at HEAD, `version` (a
  # dev_version), to the directory's release repository: the snapshot of
  # the directory with `notes_file` as its RELEASE_NOTES.md, on the release
  # repository's main, as push_snapshot! pushes a release's. Nothing is
  # committed or tagged here: a development build has no release commit.
  # Where tags can be pushed, the release repository gets the tag
  # v<version> and a GitHub prerelease with `assets`; in a cloud session
  # (branches_only?) its workflow makes both from the branch
  # release-assets/v<version>. Answers the repository and that tag.
  def push_dev_snapshot!(directory:, version:, notes_file:, assets:)
    fail!("#{version} is not a development version") unless parse_version(version)[3]
    commit = git('rev-parse', 'HEAD').to_s.strip
    tree = git('rev-parse', '--verify', '--quiet', "#{commit}:#{directory}").to_s.strip
    fail!("HEAD has no directory #{directory}/") if tree.empty?
    tree = mirror_tree(tree: tree, commit: commit, directory: directory, source: directory, tag: '')
    notes = git('hash-object', '-w', '--', notes_file.to_s).to_s.strip
    fail!("git hash-object #{notes_file} failed") if notes.empty?
    tree = with_entry(tree, 'RELEASE_NOTES.md', "100644 blob #{notes}")
    repository, release_tag = publish_snapshot!(
      directory: directory, version: version, commit: commit, tree: tree, assets: assets,
      message: "#{directory} #{version}\n\n#{directory}/ at #{commit} in #{MONOREPO}, a development build.\n"
    )
    if branches_only?
      puts "release: #{repository}'s workflow tags #{release_tag} and makes its GitHub prerelease " \
           "(https://github.com/#{repository}/actions)"
    elsif released?(repository, release_tag)
      puts "release: #{repository} has the release #{release_tag} already; left as it is"
    else
      run('gh', 'release', 'create', release_tag, '--repo', repository, '--verify-tag', '--prerelease',
          '--title', File.foreach(notes_file.to_s).first.to_s.delete_prefix('# ').strip,
          '--notes-file', notes_file.to_s, *assets.map(&:to_s))
    end
    [repository, release_tag]
  end

  # Pushes the commit of `tree` (with the shared release workflow when the
  # directory has none, snapshot_tree), whose parent is the release
  # repository's main and whose author is `commit`'s, to the release
  # repository of `directory` as main, and, where tags can be pushed, as the
  # tag v<version>. A repository that has the tag with the same tree takes
  # nothing; with another tree, or a version not above its latest, the
  # release fails. In a cloud session, `assets` go to the branch
  # release-assets/v<version> first, for the shared workflow to release them.
  def publish_snapshot!(directory:, version:, commit:, tree:, assets:, message:)
    repository = release_repository(directory)
    release_tag = "v#{version}"
    tree, shared = snapshot_tree(tree, commit)

    ensure_release_repository!(repository, directory)
    url = repository_url(repository)
    tags = remote_tags(url)
    if (existing = tags[release_tag])
      run('git', 'fetch', '--quiet', '--no-tags', url, "refs/tags/#{release_tag}")
      unless git('rev-parse', "#{existing}^{tree}").to_s.strip == tree
        fail!("#{repository} has #{release_tag} with a tree other than this snapshot's (#{commit})")
      end
      puts "release: #{repository} has #{release_tag} already, with this snapshot's tree"
      return [repository, release_tag]
    end
    released = tags.keys.filter_map { |name| name[1..] if name.start_with?('v') && VERSION.match?(name[1..]) }
    latest = released.max { |a, b| compare_versions(a, b) }
    if latest && compare_versions(version, latest) <= 0
      fail!("#{repository}'s latest release is v#{latest}; #{release_tag} would move its main back " \
            '(copy a release made before the release repositories before the next one is published)')
    end

    parent = git('ls-remote', url, 'refs/heads/main').to_s.split.first
    run('git', 'fetch', '--quiet', '--no-tags', url, 'refs/heads/main') if parent
    # A main that holds this tree already is this release's snapshot, from
    # a push that stopped before the tag: only the tag is missing.
    snapshot = if parent && git('rev-parse', "#{parent}^{tree}").to_s.strip == tree
                 parent
               else
                 commit_tree!(tree: tree, parent: parent, from: commit, message: message)
               end
    if branches_only?
      push_assets!(url, release_tag, assets) if shared && !assets.empty?
      run('git', 'push', url, "#{snapshot}:refs/heads/main")
    else
      run('git', 'push', '--atomic', url, "#{snapshot}:refs/heads/main", "#{snapshot}:refs/tags/#{release_tag}")
    end
    [repository, release_tag]
  end

  # `git commit-tree` of `tree` on `parent` (none when nil), with the
  # identity and dates of the commit `from`.
  def commit_tree!(tree:, parent:, from:, message:)
    fields = git('show', '-s', '--format=%an%x00%ae%x00%ad%x00%cn%x00%ce%x00%cd', '--date=raw', from).to_s.chomp.split("\0")
    fail!("cannot read the commit #{from}") unless fields.size == 6
    env = %w[GIT_AUTHOR_NAME GIT_AUTHOR_EMAIL GIT_AUTHOR_DATE GIT_COMMITTER_NAME GIT_COMMITTER_EMAIL GIT_COMMITTER_DATE]
          .zip(fields).to_h
    command = ['git', 'commit-tree', tree, *(parent ? ['-p', parent] : []), '-m', message]
    out, status = Open3.capture2(env, *command, chdir: REPO.to_s)
    fail!("#{command.join(' ')} failed") unless status.success?
    out.strip
  end

  # Pushes main and the tag to origin (push_to_origin!), then the
  # directory's snapshot to its release repository (push_snapshot!), then
  # creates the GitHub release there with `assets`. Each step can run again
  # after a stop: origin and the release repository take what they have
  # already, and a release that exists is left as it is.
  def push_and_release!(tag:, title:, notes_file:, assets:)
    push_to_origin!(tag)
    repository, release_tag = push_snapshot!(tag, assets: assets)
    if branches_only?
      puts "release: #{repository}'s workflow tags #{release_tag} and makes its GitHub release " \
           "(https://github.com/#{repository}/actions)"
      # origin's tag is the workflow's, a tag object of its own: the local
      # one, kept until here for the push, the snapshot and --resume, would
      # make every later `git fetch --tags` refuse ("would clobber existing
      # tag"), and with it the next release's check_tree!.
      run('git', 'tag', '--delete', tag)
      return
    end
    if released?(repository, release_tag)
      puts "release: #{repository} has the release #{release_tag} already; left as it is"
      return
    end
    run('gh', 'release', 'create', release_tag, '--repo', repository, '--verify-tag', '--title', title,
        '--notes-file', notes_file.to_s, *assets.map(&:to_s))
  end
end
