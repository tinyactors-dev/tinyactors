# tinyscript-runtime.wasm's exception tag, which a --target wasm-host module imports as
# tinyscript.exception: a guest throw and the runtime's thrown errors carry a value's bits in it, and
# the module's try_table catches both. C cannot name a tag or throw, so both are written here.

	.tagtype exception i64
	.globl exception
exception:

# ta_wasm_throw(bits): throws the tag with bits; it does not return.
	.globl ta_wasm_throw
	.type ta_wasm_throw,@function
ta_wasm_throw:
	.functype ta_wasm_throw (i64) -> ()
	local.get 0
	throw exception
	end_function
