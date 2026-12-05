#!/bin/sh
# The census of the corpus: which language features, built-ins and members the
# pinned projects use, and the tier each of the specification's features and
# members gets from it. Run census/fetch.sh first.
#
#   1. Select each project's files (census/select.rb states the rules and
#      writes them, with what each excluded, into the output): the TypeScript
#      and JavaScript files git tracks, without declaration files, vendored
#      code, build output, generated code, tests, fixtures, mocks, benchmarks
#      and tool configuration; each selected file is library or example code.
#   2. Run spec/census.xq over them, 400 files a batch, at most two sxml
#      processes at once. A file sxml cannot hold (FOUT1190: a character XML
#      cannot hold) is counted and listed as refused, not parsed. A batch is
#      run again only when its list, spec/census.xq or the catalog changed.
#   3. Aggregate (census/aggregate.xq) into $BUILD/census/census.xml: for
#      every census key, per project the files using it and the files parsed,
#      and the share averaged over the projects.
#   4. Map the keys to the specification (census/keys.xml) and apply the tier
#      rule (census/tiers.xq) into $BUILD/census/tiers.xml.
#
# Both outputs are sorted and hold no time or absolute path: two runs over the
# same commits write the same bytes.
#
# Usage: census/run.sh            (from anywhere; works in the tinyscript directory)
# Environment: SXML (default: sxml on PATH), BUILD (default: build), RUBY.
set -eu
cd "$(dirname "$0")/.."
SXML=${SXML:-sxml}
RUBY=${RUBY:-ruby}
BUILD=${BUILD:-build}
BATCH=400
corpus=$BUILD/corpus
out=$BUILD/census
mkdir -p "$out/select" "$out/batches" "$out/files"

projects=$("$SXML" xquery --context-item=spec/tinyscript.xml census/projects.xq)
ids=$(printf '%s\n' "$projects" | cut -f1)

# 1 and the batch lists of 2.
printf '%s\n' "$projects" | while IFS='	' read -r id repository commit; do
  [ -n "$id" ] || continue
  head=$(git -C "$corpus/$id" rev-parse HEAD 2>/dev/null || true)
  case $head in
    "$commit"*) ;;
    *) echo "$id: $corpus/$id is not at $commit; run census/fetch.sh" >&2; exit 1 ;;
  esac
  "$RUBY" census/select.rb "$id" "$corpus/$id" "$out/select/$id.tsv" "$out/select/$id.xml"
  rm -f "$out/batches/$id".*.new
  cut -f2 "$out/select/$id.tsv" | sed "s#^#$corpus/$id/#" |
    split -a 3 -d -l "$BATCH" --additional-suffix=.new - "$out/batches/$id."
  for list in "$out/batches/$id".*.list; do   # batches that no longer exist
    [ -e "$list" ] || continue
    [ -e "${list%.list}.new" ] || rm -f "$list" "${list%.list}.out"
  done
  for new in "$out/batches/$id".*.new; do
    [ -e "$new" ] || continue
    list=${new%.new}.list
    if cmp -s "$new" "$list"; then rm "$new"; else mv "$new" "$list"; fi
  done
  echo "$id: $(wc -l < "$out/select/$id.tsv") files selected"
done

# 2. Batches whose output is missing or older than its inputs, two at a time.
for list in "$out/batches"/*.list; do
  output=${list%.list}.out
  if [ ! -e "$output" ] || [ "$list" -nt "$output" ] ||
     [ spec/census.xq -nt "$output" ] || [ spec/mdn-surface.xml -nt "$output" ]; then
    printf '%s\n' "$list"
  fi
done | xargs -r -P 2 -I LIST sh -c '
  "$0" xquery --param=list="$1" --output="${1%.list}.tmp" --force spec/census.xq &&
    mv "${1%.list}.tmp" "${1%.list}.out" && echo "census: $1"' "$SXML" LIST

# Each project's lines: role, path in the checkout, keys.
for id in $ids; do
  cat "$out/batches/$id".*.out 2>/dev/null |
    awk -F '\t' -v prefix="$corpus/$id/" -v selected="$out/select/$id.tsv" '
      BEGIN { while ((getline line < selected) > 0) { split(line, f, "\t"); role[f[2]] = f[1] } }
      $0 != "" { path = substr($1, length(prefix) + 1); print role[path] "\t" path "\t" $2 }' \
    > "$out/files/$id.tsv"
  [ "$(wc -l < "$out/files/$id.tsv")" -eq "$(wc -l < "$out/select/$id.tsv")" ] ||
    { echo "$id: the census lines do not match the selection" >&2; exit 1; }
done

# 3 and 4.
"$SXML" xquery --context-item=spec/tinyscript.xml --param=dir="$out" \
  --output="$out/census.xml" --force census/aggregate.xq
"$SXML" xquery --context-item=spec/tinyscript.xml spec/coverage.xq \
  --output="$out/coverage.xml" --force
for area in classes functions grammar operators regular_expressions statements web; do
  "$SXML" xquery --context-item=spec/tinyscript.xml --param=area=$area spec/coverage.xq \
    --output="$out/coverage-$area.xml" --force
done
"$SXML" xquery --context-item=spec/tinyscript.xml --param=dir="$out" \
  --output="$out/tiers.xml" --force census/tiers.xq
echo "census: $out/census.xml, $out/tiers.xml"
