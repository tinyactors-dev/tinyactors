#!/bin/sh
# spec/validate.xq refuses pseudo-opcodes and operator tables that clash or name what is not
# declared (d-operator-tables): each case changes a copy of the specification with an XQuery update
# and expects validate.xq's message for it.
set -eu
sxml=${1:-sxml}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

refuses() {
    printf '%s\n' "$3" > "$work/update.xq"
    "$sxml" xquery --context-item=spec/tinyscript.xml "$work/update.xq" > "$work/spec.xml"
    if output=$("$sxml" xquery --context-item="$work/spec.xml" spec/validate.xq 2>&1); then
        echo "operator-spec: $1: accepted"
        exit 1
    fi
    case $output in
        *"$2"*) ;;
        *) echo "operator-spec: $1: $output"; exit 1 ;;
    esac
}

pseudo='/tinyscript/instructions/pseudo-instruction'
refuses 'a pseudo-opcode on a real opcode' 'A pseudo-opcode clashes with an opcode: instanceof' \
    "replace value of node $pseudo[@name = 'instanceof']/@code with '26'"
refuses 'two pseudo-opcodes on one code' 'A pseudo-opcode clashes with an opcode: assign_and' \
    "replace value of node $pseudo[@name = 'assign_and']/@code with '249'"
refuses 'a pseudo-opcode named as an instruction' 'A pseudo-opcode is misspelled or named twice: drop' \
    "replace value of node $pseudo[@name = 'in_array']/@name with 'drop'"
refuses 'an inlined instruction with an operand' 'An instruction an inlined body copies has an operand: call' \
    "insert node attribute inline { 'true' } into /tinyscript/instructions/instruction[@name = 'call']"
refuses 'an operator naming an unknown opcode' 'An operator names an unknown opcode: **' \
    "replace value of node /tinyscript/operators/binary[@text = '**']/@opcode with 'f64.pow'"
refuses 'an unknown BigInt intrinsic' 'An operator names an unknown BigInt intrinsic: -' \
    "replace value of node /tinyscript/operators/unary[@text = '-']/@bigint with 'bigint_minus'"
refuses 'an unknown BigInt comparison' 'An operator names an unknown comparison: <' \
    "replace value of node /tinyscript/operators/binary[@text = '<']/@bigint-compare with 'i32.lt'"
refuses 'a binary operator twice' 'A binary operator is declared twice: +' \
    "replace value of node /tinyscript/operators/binary[@text = '-']/@text with '+'"
refuses 'an assignment twice' 'An assignment operator is declared twice: +=' \
    "insert node <assignment text='+=' opcode='f64.add'/> into /tinyscript/operators"
refuses 'two operators on one opcode' 'Two operators share an opcode: f64.neg' \
    "replace value of node /tinyscript/operators/unary[@text = '!']/@opcode with 'f64.neg'"
refuses 'a static result of no declared type' 'A static call result is not a declared type: Object.keys' \
    "replace value of node /tinyscript/member-coverage/member[@path = 'Object.keys']/@static-result with 'list'"
echo 'operator-spec: validate.xq refuses each malformed declaration'
