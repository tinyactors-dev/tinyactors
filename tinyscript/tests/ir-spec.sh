#!/bin/sh
# spec/validate.xq refuses IR declarations that name what is not declared: each case changes a copy
# of the specification with an XQuery update and expects validate.xq's message for it.
set -eu
sxml=${1:-sxml}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

refuses() {
    printf 'declare boundary-space preserve;\n%s\n' "$3" > "$work/update.xq"
    "$sxml" xquery --context-item=spec/tinyscript.xml "$work/update.xq" > "$work/spec.xml"
    if output=$("$sxml" xquery --context-item="$work/spec.xml" spec/validate.xq 2>&1); then
        echo "ir-spec: $1: accepted"
        exit 1
    fi
    case $output in
        *"$2"*) ;;
        *) echo "ir-spec: $1: $output"; exit 1 ;;
    esac
}

kind='An IR node kind names an undeclared operand or representation'
steps="An IR node kind's steps do not match its children"
fragment='An IR fragment uses an undeclared parameter'
tree="An IR fragment's tree does not match its node kinds"
driver="An IR driver's tree does not match its node kinds"
driver_parameter="An IR driver uses an undeclared parameter"

refuses 'an undeclared operand' "$kind" \
    "replace value of node /tinyscript/ir/node[@name = 'br']/@operands with 'label depth'"
refuses 'an undeclared result representation' "$kind" \
    "replace value of node /tinyscript/ir/node[@name = 'drop']/@result with 'text'"
refuses 'a child expecting an undeclared representation' "$kind" \
    "replace value of node /tinyscript/ir/node[@name = 'if']/child[1]/@expects with 'truthy'"
refuses 'a step naming an operand the kind lacks' "$kind" \
    "replace value of node /tinyscript/ir/node[@name = 'local_get']/emit/unsigned/@operand with 'global'"
refuses 'an unknown instruction' "$kind" \
    "replace value of node /tinyscript/ir/node[@name = 'drop']/emit/opcode/@name with 'drop.twice'"
refuses 'a child with no step' "$steps" \
    "delete node /tinyscript/ir/node[@name = 'binary']/emit/child[1]"
refuses 'a fragment naming an undeclared parameter' "$fragment" \
    "replace value of node (/tinyscript/ir/fragment[@name = 'nullish_local']//local_get)[1]/@local with '\$nowhere'"
refuses 'a fragment using an undeclared parameter' "$fragment" \
    "replace value of node /tinyscript/ir/fragment[@name = 'box_number']//use/@parameter with 'nothing'"
refuses 'a fragment parameter of an undeclared kind' "$fragment" \
    "replace value of node /tinyscript/ir/fragment[@name = 'value_is_native']/parameter/@kind with 'string'"
refuses 'a fragment node of an undeclared kind' "$tree" \
    "rename node /tinyscript/ir/fragment[@name = 'unbox_number']/unary as 'negate'"
refuses 'a fragment node missing a child' "$tree" \
    "delete node (/tinyscript/ir/fragment[@name = 'nullish_local']//i64_const)[1]"
refuses 'a driver reading an undeclared local' "$driver" \
    "replace value of node (/tinyscript/ir/driver[@name = 'construct']//local_get)[1]/@local with 'nowhere'"
refuses 'a driver whose body leaves no value of its result' "$driver" \
    "replace node /tinyscript/ir/driver[@name = 'construct']/call_intrinsic with <local_set local='receiver'><local_get local='0'/></local_set>"
refuses 'a driver statement that leaves a value' "$driver" \
    "insert node <local_get local='0'/> before /tinyscript/ir/driver[@name = 'construct']/call_intrinsic"
refuses 'a driver sized by an undeclared parameter' "$driver_parameter" \
    "replace value of node /tinyscript/ir/driver[@name = 'construct']/@parameters with '\$missing'"
rewrite='An IR rewrite rule is malformed'
refuses 'a rewrite matching an undeclared node kind' "$rewrite" \
    "replace value of node /tinyscript/ir/rewrites/rewrite[@name = 'fold-eqz-const']/match/@kind with 'bogus'"
refuses 'a rewrite replacing with an unbound variable' "$rewrite" \
    "replace value of node /tinyscript/ir/rewrites/rewrite[@name = 'cancel-unbox-box-number']/replace/@splice with 'missing'"
echo 'ir-spec: validate.xq refuses each malformed declaration'
