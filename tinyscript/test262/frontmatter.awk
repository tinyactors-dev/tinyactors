# Read a test262 file's YAML frontmatter (between /*--- and ---*/) and print
# shell assignments: flags, includes, features (space-separated), negative_phase,
# negative_type and esid. Only the keys the runner and clause reports need are
# read; values keep only characters safe inside single quotes.
function clean(text) {
    gsub(/[^A-Za-z0-9_.$,\/% -]/, " ", text)
    gsub(/,/, " ", text)
    gsub(/^ +| +$/, "", text)
    gsub(/  +/, " ", text)
    return text
}
function add(key, text) {
    text = clean(text)
    if (text == "") return
    value[key] = value[key] == "" ? text : value[key] " " text
}
BEGIN { inside = 0; key = "" }
/\/\*---/ { inside = 1; next }
/---\*\// { if (inside) exit; next }
!inside { next }
{
    line = $0
    if (match(line, /^[A-Za-z_]+:/)) {
        key = substr(line, 1, RLENGTH - 1)
        rest = substr(line, RLENGTH + 1)
        if (key == "flags" || key == "includes" || key == "features" || key == "esid") {
            sub(/#.*/, "", rest)
            add(key, rest)
        } else if (key != "negative") key = ""
        next
    }
    if (key == "negative" && match(line, /^ +(phase|type): */)) {
        field = line
        sub(/^ +/, "", field)
        name = substr(field, 1, index(field, ":") - 1)
        add("negative_" name, substr(field, index(field, ":") + 1))
        next
    }
    if ((key == "flags" || key == "includes" || key == "features") && match(line, /^ *- /)) {
        add(key, substr(line, RLENGTH + 1))
        next
    }
    if (line ~ /^[^ ]/) key = ""
}
END {
    n = split("flags includes features negative_phase negative_type esid", keys, " ")
    for (i = 1; i <= n; i++) printf "%s='%s'\n", keys[i], value[keys[i]]
}
