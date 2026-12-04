#!/bin/sh
# The official index supplies entry documents, including nonstandard names.
set -eu
runner=$1
suite=$2
shift 2
case_ids=" $* "
selected=0
passed=0
mandatory=0
mandatory_passed=0
while read -r id requirement entry resources; do
    if [ "$#" -gt 0 ]; then
        case "$case_ids" in *" $id "*) ;; *) continue ;; esac
    fi
    selected=$((selected + 1))
    if [ "$requirement" = mandatory ]; then mandatory=$((mandatory + 1)); fi
    if "$runner" "$suite/$entry"; then
        passed=$((passed + 1))
        if [ "$requirement" = mandatory ]; then mandatory_passed=$((mandatory_passed + 1)); fi
    fi
done < "$suite/index.txt"
printf '%d/%d fixtures passed (%d/%d mandatory, %d/%d optional)\n' \
    "$passed" "$selected" "$mandatory_passed" "$mandatory" \
    "$((passed - mandatory_passed))" "$((selected - mandatory))"
[ "$selected" -gt 0 ] && [ "$selected" -eq "$passed" ] && { [ "$#" -eq 0 ] || [ "$selected" -eq "$#" ]; }
