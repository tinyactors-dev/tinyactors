# Native drivers

A built-in that has to call arbitrary guest code (a promise reaction's handler, an array callback, a getter,
a reviver) cannot call it from C and continue (`d-native-reentry`). Guest code runs in the interpreter's run loop, which
returns to the host whenever a run's fuel is spent, an effect needs the host, or a generator
yields, and no C frame may stay below a guest frame across those returns.

Such a built-in is written in TypeScript under `builtins/*.ts`. The build compiles those files ahead
of time (`tools/compile-builtins.c`) into one read-only register-bytecode module, the
`static const ta_builtins_module`, and a native whose fast path in C meets guest code (a Proxy, a
getter or setter, a species or callback of the program's, a conversion that runs a `valueOf`) enters
one of its exported functions with `ta_call_builtin_bc`. The built-in then runs as ordinary frames on
the interpreter's `ta_frame` stack, so its calls back into the program are ordinary calls (see
"Built-ins in bytecode" below). The C natives keep the plain cases: dense arrays, primitive
arguments, built-in collections, and the leaf work of Temporal, Intl, URL, RegExp and the rest.

For hot callback loops whose callback is a simple loop-free `fast_entry` function, a native may run
the callback synchronously in C (`ta_visit_fast` in `src/visit-fast.c`) with `ta_cell_undo_log`
rollback, and hand the rest of the loop to bytecode at the exact same index on a throw, low fuel or
a bailout.

A native driver is the mechanism under the scheduler: a state machine in C whose state is a frame's
locals. A step returns to the interpreter with the request it needs, and the interpreter resumes
the driver with the request's result or exception at a later step of its run loop. The mechanism
is in `src/driver.c`, and six kinds use it (`enum ta_driver_kind`, `ta_driver_kinds`):

| Kind | What it runs |
|---|---|
| `TA_DRIVER_JOBS` | the promise job loop (`src/promise.c`) |
| `TA_DRIVER_RESOLVE` | a promise resolved with an object: its `then` read and called |
| `TA_DRIVER_ASYNC` | an async function's body |
| `TA_DRIVER_AWAIT` | an await on a thenable |
| `TA_DRIVER_ASYNC_GENERATOR` | an async generator's request queue |
| `TA_DRIVER_REPLAY` | a restartable native whose conversion ran guest code, started again (`src/native.c`) |

## The driver frame

Every driver runs in a frame whose function is `ta_driver_function`, one prepared function shared
by every executor and module. Its `continuation` kind is `TA_CONTINUATION_DRIVER`; it has no guest
instructions or exception-handler table. The frame's `position` holds its resume state:

| State | What it means |
|---|---|
| `TA_CONTINUATION_RETURNED` | the outstanding request's result is on the value stack |
| `TA_CONTINUATION_THREW` | the outstanding request threw; the exception is on the value stack |
| `TA_CONTINUATION_CONTINUE` | no request; the next step runs |

Both run loops dispatch a runtime frame by its continuation kind, through `ta_continuation_resume`,
which hands a driver to `ta_driver_resume`. A guest `unreachable` still traps. A linked bridge uses
`TA_CONTINUATION_BRIDGE`: its return or throw restores the caller's module and realm before passing
the outcome on. The WebAssembly runtime's `TA_CONTINUATION_HOST` is a nested run's boundary:
reaching it stops the run with the frame intact, without manufacturing a trap. Its caller consumes
the return or forwards the exception to the external engine.

One rule keeps the catch honest: **the frame's position is returned exactly while a request is
outstanding, and continue while a step runs.** The unwinder recognizes the continuation kind and
catches only an outstanding request, never an error a step raises itself. It gives drivers and
bridges the thrown value on the value stack, as it gives a tagged catch its payload, so a collection
or offload while the run is paused between the unwind and the resume finds it there (the executor's
thrown value is no root).
A step that resumes from a result or with no request first collects when the heap's gap is low,
as an intrinsic's step does, so a driver that builds a large result in a fixed heap reclaims what
its earlier steps left; one that resumes from a throw does not.

The frame has `TA_DRIVER_SLOTS` (8) locals. Local 0 holds the driver's kind and its step
(`kind + 256 * step`); locals 1 to 7 hold its operands as values. The collector roots them as it
roots any frame's locals, parking a session copies them with the frame, and a generator saves only
its own body's frame, so a driver below an async body needs nothing special. A driver that needs
more state keeps a guest array in one of its operands.

## Steps

A kind is a function

```c
bool steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
```

registered in `ta_driver_kinds`. The input says how the driver resumes (started, a request
returned a value, a request threw a value) and at which step. Before a step runs, the value stack
is back at the frame's base and the position is continue. A step does bounded work and ends in exactly one
of these:

- **A request.** `ta_driver_call` calls a value with a receiver and arguments through the
  interpreter's generic call (`ta_call_native`). `ta_driver_await` marks a request the kind starts
  itself: a guest body's frame, or a pending error the run loop answers on the stack (the promise
  job take). Both record the step that takes the outcome and set the position to returned. If the request
  starts a frame, the run loop goes on in it; if it finishes at once, its result is on the stack and
  the returned continuation resumes the driver at the run loop's next step, for one unit of fuel.
- **A return.** `ta_driver_return` gives the driver's value to its caller as a frame's return
  does (`ta_leave_frame`), with the frame's truth conversion and return mode, and at the bottom of
  the stack ends the export or the job drain.
- **A throw.** `ta_driver_throw` pops the frame and throws the value.

A driver never resumes synchronously: a request that finishes at once still returns to the run
loop, so no C loop or C recursion grows with the number of native callees, and every step is
charged fuel. A run can therefore pause between any two steps of a driver, its frame on the stack,
and resume after a park, a yield or an effect as any frame does. Session offloads preserve the
continuation kind and state through the existing driver and bridge code tags and position values;
they carry live frames, including a driver paused between catching an exception and resuming.

`ta_driver_start` pushes a driver's frame with its kind, up to seven operands, and the truth
conversion and return mode its return applies; it runs no step itself, the run loop's next step
does.

## The promise job loop

The job loop is the driver kind `TA_DRIVER_JOBS`. It starts at the end of a module's evaluation
(the jobs it queued) and when an export ends with jobs queued (the drain, which keeps the export's
outcome on the value stack below the driver and gives it back when the driver returns). Each step
takes one job:

- In a drain, the take goes through the run loop, which decides with its remaining fuel whether
  the job starts or the drain ends with the rest of the queue waiting for the next call.
- A reaction job calls its handler, then its capability's resolve or reject with the handler's
  result or exception; a missing handler passes the argument through.
- A thenable job calls the thenable's then with the promise's resolving functions, then calls
  reject with what then throws.
- An async function's job (its handlers are its promise) starts the async kind, which resumes the
  body with the job's argument; an async generator's (its handlers are the generator) starts the
  async generator kind at its reaction.

## Resolving functions

A promise's resolve and reject are natives (`PROMISE_RESOLVE_FUNCTION`, `PROMISE_REJECT_FUNCTION`),
each a bound function over its native with length 1 and the name "", as `CreateBuiltinFunction`
makes them. Both are bound to one array, `[promise]`, which the first call of either empties: an
empty array is the shared alreadyResolved flag. A rejection, a fulfilment with a primitive and a
promise resolved with itself settle in C, and so does an object whose then a plain read gives: a
data property on an ordinary record's chain, or none, which makes it no thenable. Otherwise
resolving with an object starts the driver kind `TA_DRIVER_RESOLVE`, which reads the object's then through `Reflect.get` (a getter or a proxy's
trap may run), then queues a thenable job when it is callable, fulfils with the object when it is
not, and rejects with what the read threw. An accessor, a proxy or another kind of object on the
chain leaves a read to `Reflect.get`.

## Awaits

An await (of an async function or an async generator) makes its value a promise, PromiseResolve:
the value itself when it is a promise whose constructor is `Promise`, otherwise a new promise
resolved with it; then it gives that promise the awaiting body's reaction. When the constructor and
the then are plain reads this happens in C at once (`ta_promise_await_now`); otherwise the awaiting
driver starts the kind `TA_DRIVER_AWAIT` as its request, which reads them through `Reflect.get`
and returns, or throws what reading the constructor threw.

## Promise's methods in bytecode

The Promise constructor, `then`, `catch`, `finally`, `resolve`, `reject`, `withResolvers`, `try`
and the combinators (`all`, `allSettled`, `any`, `race`, `allKeyed`, `allSettledKeyed`) answer in C
when nothing they read runs guest code: a promise of `%Promise%` with its own species and then,
a dense array of such promises, an executor that is the only call. Otherwise they enter
`builtins/promise.ts`, which reads a species constructor, makes a capability (through a
constructor's executor), iterates, and calls then, resolve and reject as ordinary calls of its
frame. So does an async-from-sync iterator's step whose value's PromiseResolve runs guest code. The
function objects a promise hands out stay C's: the resolving functions, a capability's executor
(`prom_executor`), the combinators' element functions (`prom_element`, an allSettled element's two
sharing one called flag; the last one settles through `promCallVoid`), and finally's reactions and
thunks (`prom_finally`, `prom_thunk`). The other `prom_*` leaves make a promise over a prototype,
its resolving functions, PerformPromiseThen, IsPromise, IsConstructor, the keyed result object, an
AggregateError, an internal list's append and a promise's settlement.

## Async functions

An async function's body is a generator whose yield is an await. Its call starts the driver kind
`TA_DRIVER_ASYNC` with a new promise, the call's result. Each run resumes the body with next, or with
throw for a rejection:

- a throw rejects the promise; a return resolves it, through the resolve kind when the value is an
  object;
- an await gives its promise the reaction `[generator, promise, promise]`, whose job the job loop
  runs as this kind again;
- an await that throws before it waits (a constructor's getter) resumes the body with throw.

Its operands: the generator, the promise, whether to resume with throw, the value, and whether this
run is the call, whose result is the promise. A resolve or an await that needs guest code is a
nested driver, a request like a call.

## Async generators

An async generator's next, throw and return queue a request with a new promise, the call's result,
and start the kind `TA_DRIVER_ASYNC_GENERATOR` unless a run is under way. Its state is a guest
array its generator record names: whether a run is under way, whether the body has completed, the
queue's head, whether the body has started, what the pending await is for, and the inner iterator
of a `yield*`, then the queue, three slots a request (its kind, value and promise). A run takes the
head request: it resumes the body, or forwards the request to the inner iterator of a `yield*`, or
settles it at once when the body has completed. The body gives back a yield, a `yield*`, an await
or its end; a yield and a return await their value first. An await's reaction has the generator as
its capability and handlers, and its job starts the kind again at the reaction, which goes on with
what the await was for. Settling a request's promise resumes the queue, until the body awaits or
the queue is empty. A `yield*` reads the iterable's `@@asyncIterator`, or its `@@iterator` for a
sync iterator, and the iterator's next once, then forwards each request with calls and reads
through `Reflect.get`.

## Array's callback methods

`forEach`, `map`, `filter`, `some`, `every`, `find`, `findLast`, `findIndex`, `findLastIndex`,
`reduce` and `reduceRight` start in C. Over an array receiver, or an ordinary object whose `length`
is a data property holding a primitive, read and converted in C, with `map`'s and `filter`'s
species plainly `%Array%`, the native starts the loop in C (`ta_visit_start`, `src/visit-fast.c`): the
result is an array made in C (`map` past 2^32 - 1 elements is a RangeError, after the callback's
check), and while the receiver is a dense array and the callback a pure register block, each call
runs transactionally in the native (`ta_run_fast_function`), with no frame of its own, its cost
taken from the run's fuel. The loop stops at a hole, an accessor, a receiver that is no longer
dense, low fuel or a callback that bails; the rest runs in bytecode as `arrVisit`
(`builtins/array.ts`) from that index, with the length read at the start, the result or the
accumulator, and whether a reduce has one.

Any other call runs in `arrVisit` from the start: a receiver that is a Proxy, a String object, a
function, a typed array given to an Array method, or an object whose length is a getter or an
object; a species of the program's; and every `flatMap`. It reads LengthOfArrayLike, checks the
callback, makes `map`'s, `filter`'s and `flatMap`'s result by ArraySpeciesCreate, and reads each
element with HasProperty and Get (the `find` methods Get every index), so a proxy's traps run in the
order the specification gives; the results are written with CreateDataPropertyOrThrow. `flatMap`
is FlattenIntoArray at depth one with its mapper. Each callback call is a call of the built-in's
frame, so it may call back into a built-in, yield its fuel or wait for its host. A callback that
throws throws out of the method.

A call of `forEach`, `map`, `filter`, `some` or `every` with its callback written in place, an arrow
function or a function expression (`orders.map((order) => order.total)`), and `reduce`'s with its
initial value too, compiles to a loop in the caller (`ta_tree_array_visit`,
`src/lower-tree-expression.c`) that runs instead of the method when the method read is the native and
`ta_array_plain_visit` (`src/visit-fast.c`) lets it: an array receiver, no Proxy in the session,
`map`'s and `filter`'s species plainly `%Array%`, and a callback the C loop does not run itself, or
one over at most 8 elements, fewer than the native's start is worth. The loop reads the length at
the start, calls the callback for each index the array or its chain has (HasProperty, then Get) as
any call is made, and makes `map`'s and `filter`'s result as the native does. Any other receiver,
a patched method or another callback makes the method's call.

## Typed arrays' callback methods

%TypedArray%.prototype's `every`, `filter`, `find`, `findIndex`, `findLast`, `findLastIndex`,
`forEach`, `map`, `reduce`, `reduceRight` and `some` start the same way: the receiver is validated
first (a TypeError for another value or a detached buffer), then the callback, in C. With the
default species (`ta_typed_default_species`), `map`'s result is made in C before the loop, and the
fast loop runs as an array's does; the rest is `taVisit` (`builtins/typed-array.ts`), which visits
every index below the length read at the start (its Get undefined once the buffer is detached),
makes `map`'s result before the loop and `filter`'s after it, with the kept elements' count, by
TypedArraySpeciesCreate (`taSpeciesCreate`: SpeciesConstructor, then `ta_typed_check`: a typed
array, not detached, at least as long as asked, of the receiver's content type), and stores a
mapped value with Set, its conversion guest code when it is an object.

`%TypedArray%.prototype.slice` with a species of the program's is `taSlice`, after the native has
converted its start and end: the result is made by TypedArraySpeciesCreate, then the receiver's
elements from the start that it still holds are copied (`ta_typed_copy`).

`%TypedArray%.from(source, mapfn, thisArg)` and `%TypedArray%.of` are `taFrom` and `taOf` in
`builtins/typed-array.ts`: an iterable's values are listed first, the target is made with `this`
and checked (`ta_typed_check`: TypedArrayCreateFromConstructor), then each value, mapped when
`mapfn` is given, is Set. With no `mapfn`, an intrinsic constructor and a source that is no other
iterable, the native copies it at once.

`Map.prototype.forEach` and `Set.prototype.forEach` walk the collection (a subclass instance's
boxed one) with a cursor of its ordered table (the insertion ordinal after the last entry visited
and the slot hint), reading the table again at each entry: an entry added during the walk is
visited, one deleted is not. Each entry calls `callback(value, key, receiver)` with `thisArg` (a Set
passes the value as both), in C while the callback is a pure register block that runs fast; the
rest is `collForEach` (`builtins/collections.ts`) from the cursor, which `coll_entry` advances.

`Map.prototype.getOrInsertComputed` and `WeakMap.prototype.getOrInsertComputed` check the receiver,
a WeakMap's key (an object or a symbol not in the registry), then the callback, and read -0 as +0.
A present key's value is answered at once; for a missing key the callback runs in C when it runs
fast, else `collCompute` calls it. Its value is then stored for the key (`coll_put`), overwriting
an entry the callback added, and returned.

## Iteration in bytecode

A built-in that takes an iterable is a function of `builtins/iterator.ts`, `builtins/array.ts` or
`builtins/typed-array.ts`, whose GetIterator, IteratorStep and IteratorClose (`iterOpen`,
`iterStep`, `iterClose`, `iterCloseThrow`) read and call through the built-in's frame, so a getter, a
proxy's trap or an iterator of the program's may call back into a built-in, yield its fuel or wait
for its host.

- Iterator.prototype's `forEach`, `some`, `every`, `find`, `reduce`, `toArray`, `includes` and
  `join` are `iterConsume`; `map`, `filter`, `take`, `drop`, `flatMap`, `chunks` and `windows` are
  `iterHelper`, which checks the arguments (a refused one closes the receiver with its error, before
  `next` is read), reads `next` once (GetIteratorDirect) and makes an iterator helper
  (`iter_helper_make`) whose callback slot holds the helper's record. `Iterator.concat` is
  `iterConcat`, `Iterator.from` is `iterFrom` (its wrapper's `next` and `return` are
  `iterWrapStep`). A helper's `next` and `return` are `iterHelperStep`, after
  `ta_iterator_method_start` (`src/iterator-guest.c`) has checked the receiver and its generator
  state: running while its step runs (a `next` then is a TypeError), completed once it is done or
  anything in it throws, and completed at once by a `return` before the first `next`.
- `Array.from` when C does not walk the items (a mapping function, a `this` other than `Array`,
  items other than a plain array, string, Map, Set or built-in iterator, or a getter of the
  program's anywhere) is `arrFrom`; `Array.of` with another constructor is `arrOf`.
- `Object.groupBy` and `Map.groupBy` are `iterGroupBy`: the target, an object with a null prototype
  or a new Map, is made in C, and each value's group is found or made by `coll_group` (a Map's key
  `-0` as `+0`).
- `Math.sumPrecise` is `iterSum`: each value must be a Number, else a TypeError closes the iterator;
  the exact sum (Shewchuk's non-overlapping partials, with a count of overflows past 2^1024) is
  `math_sum_list`, in C.
- `Object.fromEntries` is `iterFromEntries`, each key through ToPropertyKey (`objToKey`).
- `Intl.ListFormat`'s `format` and `formatToParts` of an iterable other than an array, and
  `new URLSearchParams(iterable)` for an object with an `@@iterator` other than an array, a URL or a
  URLSearchParams, are `iterCollect`: the values listed, then the native called with the list.
- `new Int8Array(iterable)` and the others, for an object with an `@@iterator` other than an array, a
  typed array or an ArrayBuffer, are `taConstruct`: the values listed, a typed array made by
  `ta_typed_create`, each value Set with its conversion.

## Sorting in bytecode

`%TypedArray%.prototype.sort` and `toSorted` with a comparator, and `Array.prototype.sort` and
`toSorted` with one or over a receiver whose reads, writes or ToString meet guest code (a Proxy, an
object that is no array, an element that is an accessor or an object, an index accessor on a sparse
array's chain), are `arrSort` in `builtins/array.ts`; every other call sorts in the native.
`ta_sort_start` (`src/visit-fast.c`) decides, validates a typed receiver and makes a typed `toSorted`'s
result. `arrSort` is SortIndexedProperties: it reads the elements with HasProperty and Get (sort
skips holes, undefined sorts last uncompared), merges bottom up, stably, each comparison a call of
the comparator whose answer is ToNumber (NaN is +0) or the two values' strings' order, and writes
the values back with Set, deleting the indices past them.

## JSON in bytecode

`JSON.stringify` and `JSON.parse` with a reviver run in bytecode (`builtins/json.ts`, see Built-ins
in bytecode) once they meet guest code. The native serializer answers first and gives up, having run
nothing, at a replacer function, a toJSON, an accessor, a BigInt, a proxy, a replacer array it does
not read as dense, or a Number or String object as the space; `jsonStringify` then follows
SerializeJSONProperty, its getters, traps, toJSON and replacer calls ordinary calls. A callable
reviver sends `JSON.parse` to `jsonParse`: the text is parsed in C with a snapshot of each value's
source text, and InternalizeJSONProperty runs in bytecode, writing each child back with
`Reflect.defineProperty` and `Reflect.deleteProperty` and giving the reviver a `context.source` for
a primitive that is still the one parsed. A program's JSON call whose member was replaced by an
accessor reads the member by Get, its getter a call, and calls what it answers (`jsonCallLive`).

Its leaf intrinsics, which run no guest code: `json_quote` (QuoteJSONString), `json_parse_source`
(the value and its snapshot), `json_wrapper` (a Number, String, Boolean or BigInt object's
primitive), `json_is_raw` (a raw JSON object's text) and `json_native` (a built-in function no
program can replace, such as `Reflect.apply`).

## Replacement functions in bytecode

`String.prototype.replace` and `replaceAll` and `RegExp.prototype[@@replace]` with a callable
replacement over a string find the matches in C first, as @@replace collects its results before it
calls anything: a string pattern's positions (`ta_string_replace_matches`, `builtin-string.c`), or a
RegExp's matches by its built-in exec (`ta_regexp_replace_matches`, `builtin-regexp.c`), each kept
as the call's arguments (the match, its captures, the position, the string and, for named groups,
the groups object). `rxReplaceFound` (`builtins/regexp-protocol.ts`) then calls the function with
each, converts its value with ToString, and `regexp_compose` writes the text once in C. A receiver
that is no string, a Symbol pattern, or an object pattern other than a RegExp whose exec, flags and
@@replace are the built-in ones keeps the guest body.

## The replay driver

The kind `TA_DRIVER_REPLAY` (`src/native.c`) converts the arguments, options and property-bag fields
of a restartable native: one whose `native-abi` entry is `restartable="true"`
(`ta_native_restartable`), as Date's constructor and setters, the RegExp methods, the Math functions
that convert their arguments, `parseInt`, `isNaN`, `atob`, `btoa`, `URL`, `TextEncoder`'s `encode`
and every Temporal native are. Any native constructor restarts this way when its new target is a
Proxy, whose get trap reads the prototype (`ta_constructor_prototype`). While such a native's C call runs, `state->replay` points to its journal. A conversion
that needs guest code (`ta_primitive_by_methods`: a valueOf, toString or @@toPrimitive of the
program's, or a getter for one) takes the primitive the journal logged at its cursor, or, past the
last, asks for the next and unwinds the native, which has changed nothing yet. `ta_call_native` then
starts the driver, which runs ToPrimitive on guest frames, logs the object and its primitive, and
calls the native again from the start; the journal answers its conversions in order, so the same
object passed twice converts twice, and a throw stops the conversions after it. A retry that asks for
another conversion continues the same driver. A native marked restartable must make no observable
change before its last conversion. The driver finds an object's conversion methods by ordinary
lookups, so it converts no Proxy: a Proxy argument meets the Proxy gate first (`ta_native_proxy`),
where a native with a route in bytecode takes it and any other refuses.

Its operands: an array holding the call's `frame[0]`, its callee, its arguments and then the
journal's (object, primitive) pairs; the argument count; whether the call constructs; the object to
convert; its hint, with `TA_REPLAY_EXOTIC` when its @@toPrimitive is the program's;
OrdinaryToPrimitive's attempt; and how many pairs the journal holds.

## DisposableStack in bytecode

DisposableStack.prototype's `use` and `dispose` and AsyncDisposableStack.prototype's `use` and
`disposeAsync` are built-ins in bytecode (`builtins/disposable.ts`); `adopt`, `defer`, `move` and the
`disposed` getter run in C (`src/builtin-disposable.c`). A stack is a boxed record whose primitive is
an internal array of its resources, three values each (the value, the method, and how the method is
called), or undefined once disposed. The bytecode reads the array through the privileged intrinsic
`disp_list` (which checks the brand, throws the ReferenceError of a disposed stack and takes the
array when disposing), reads a dispose method as any property read, so a getter or a proxy's trap is
a call of its frame, calls each method with `invokeCallback`, and wraps a later error with the kept
one through `disp_suppressed`. `disposeAsync` is an async function: its awaits are the async
function's, and the promise it returns is the call's result.

Its operands: the stack (`disposeAsync`: its promise), the resources taken by `dispose`, the next
resource (counting down), whether an error is kept and which, `use`'s value (`disposeAsync`: its
flags: an await owed, an await paid, a job's run), and the value a resumed run's await settled with.

## Set methods and collection constructors in bytecode

Set.prototype's `union`, `intersection`, `difference`, `symmetricDifference`, `isSubsetOf`,
`isSupersetOf` and `isDisjointFrom` run in C when the argument is a plain Set whose `size`, `has` and
`keys` are the built-in ones; with any other set-like they are `collSetMethod` in
`builtins/collections.ts`. It checks the receiver, reads GetSetRecord's `size`, `has` and `keys` as
property reads (a getter or a proxy's trap is a call of its frame), then walks the receiver by index
or steps the iterator `keys` returns, as the specification chooses by the two sizes. The receiver's
elements and the result Set are read and written through the leaves `coll_set_value`,
`coll_set_size`, `coll_set_next`, `coll_set_element`, `coll_set_new`, `coll_set_has` and
`coll_set_put`.

`new Map`, `new Set`, `new WeakMap` and `new WeakSet` of a plain array or collection with the
intrinsic adder build the table in C; any other iterable, or an adder of the program's, makes the
empty collection in C and fills it with `collFill` (AddEntriesFromIterable), whose iteration is
`builtins/iterator.ts`'s GetIterator, IteratorStep and IteratorClose.

An entry point a native calls takes every parameter as `unknown`: C passes tagged values, and a
parameter typed `boolean` or `number` would be compiled unboxed.

## Array element methods and typed array fills in bytecode

Array.prototype's `reverse`, `toReversed`, `with`, `toSpliced`, `copyWithin`, `fill`, `unshift`,
`shift`, `push`, `includes`, `indexOf`, `lastIndexOf`, `join`, `toString` and `at` run in the array native
unless the receiver is a Proxy, a getter is on the way (an index accessor on the receiver or its
chain, a `length` getter), or `join` meets an element whose ToString is the program's
(`src/array-guest.c` decides). Then they are `arrElements` in `builtins/array.ts`, each in its
specification's order of LengthOfArrayLike, the arguments' ToIntegerOrInfinity, HasProperty, Get,
Set and DeletePropertyOrThrow. A list of locales that is a Proxy, given to an Intl constructor or
method, is copied by `arrLocales` before the native takes it. A typed array's fill from an array-like
whose element's Get or conversion is guest code finishes in `taFill` (`builtins/typed-array.ts`).
ToString of an array with an index getter of its own or on an array of its chain runs its `join` there
too, on a guest frame.

## Natives whose arguments convert in guest code

String's methods, `String`, `Number`, Number's `toFixed`, `toPrecision` and `toExponential`,
`String.fromCharCode`, `fromCodePoint` and `raw`, `Math.max`, `min` and `hypot`, `Array.prototype`'s
`indexOf` and `lastIndexOf` over an array-like, `flatMap` and `toLocaleString` (Array's and
%TypedArray%'s), and RegExp's `@@match` and `@@replace` with a program's `exec` run in their natives
while every argument is a primitive. When one is an object or a Symbol, `ta_visitor_route`
(`src/builtin-array.c`) gathers the arguments and the call runs in `arrWide` (`builtins/array.ts`),
whose mode is the member's place in the specification's `array-visitors` list. It converts each
argument in the specification's order, then calls the realm's native over the primitives; RegExp's
two members are `rxMatch` and `rxReplace`. A computed key reaches it the same way: nothing is linked
per program, and nothing is compiled at run time.

## Array iterators and Array.fromAsync in bytecode

An array iterator's step over a Proxy, or over an array-like whose `length` is a getter, is
`arrIterStep` in `builtins/array.ts`: it reads the iterator's source, index and kind through
`arr_iter_read`, the source's `length` and element as property reads (the proxy's traps, the
getters), sets the next index before the element is read through `arr_iter_write`, and answers the
iteration result for `next()` or the value or done marker for a for-of's step through
`arr_iter_answer`.

`Array.fromAsync` is `arrFromAsync`, an async function: its awaits are the async function's, every
abrupt completion rejects its promise, and a sync iterator is stepped as CreateAsyncFromSyncIterator
steps it, a rejected value closing the iterator. A constructor `this` (`arr_is_constructor`) makes
the result; a Proxy result is defined into through `Reflect.defineProperty` (`arr_native`).

## Species in bytecode

Array.prototype's `slice`, `splice`, `concat` and `flat` run in the array native unless the
receiver or an item to concat is a Proxy, a `length` or `Symbol.isConcatSpreadable` is a getter, an
index getter is on the way, or the receiver's species is not plainly `%Array%`
(`ta_species_start` in `src/array-guest.c` decides). Then they are `arrSpecies` in
`builtins/array.ts`: ArraySpeciesCreate reads `constructor` and its `@@species` as property reads,
takes another realm's `%Array%` as undefined (`arr_other_realm_array`) and constructs the species
with `new`; the elements are copied with HasProperty, Get and CreateDataPropertyOrThrow, and the
result's `length` is set last (a Proxy's through `Reflect.set`). `%TypedArray%.prototype.subarray`
and the buffers' `slice` with a start or end that is an object, or a species that is not plainly the
receiver's kind's, are `taView` in `builtins/typed-array.ts`: SpeciesConstructor falls back to the
receiver's kind (`ta_view_default`), and the result is checked (`ta_view_check`) and, for a
buffer, filled with the receiver's bytes still in it (`ta_view_copy`).

## Iterator.zip in bytecode

`Iterator.zip` and `Iterator.zipKeyed` are `iterZip` in `builtins/iterator.ts`: the options, the
iterables (each by GetIteratorFlattenable) and the padding are read in the specification's order, an
abrupt completion closing the iterators opened so far, last first (IteratorCloseAll). The result is
an iterator helper of the kind `TA_HELPER_ZIP` (`iter_helper_make`) whose callback slot holds the
zip's record; its `next` and `return` are `iterZipStep`, one round of IteratorZip's closure, which
sets the helper's generator state (`iter_helper_state`) and answers through `iter_result`.

## Built-ins in bytecode

A reentrant built-in is written in strict TypeScript under `builtins/NAME.ts`. The build compiles
every such file ahead of time (`tools/compile-builtins.c`) into one read-only module of register
bytecode, `static const ta_builtins_module` (`build/builtins-bc.inc`), with an id per exported
function (`TA_BUILTIN_BC_*`). A native enters one with `ta_call_builtin_bc`, through a starter
function of `src/builtins.c` when the native lives in a `src/builtin-*.c` file: a bridge frame keeps
the running module and realm, and the built-in runs as an ordinary frame of register code, so its
getters, traps and callbacks are ordinary calls, and fuel, host effects, collections and
hibernation work in it as in any guest code. Nothing is compiled at run time and an idle session
holds no byte of it. Its sources call privileged intrinsics by name, which a program's module may
not, and read no global (they cannot see a program's replaced members). Its string literals sit in a
range of their own (from `TA_BUILTINS_LITERAL_BASE`), and its closures carry their own flag and the
guest realm that made them.

`builtins/invoke.ts` holds Invoke(V, P) with no arguments (`Object.prototype.toLocaleString`'s
Invoke(this, "toString") and `Date.prototype.toJSON`'s Invoke(O, "toISOString")),
`%IteratorPrototype%[@@dispose]` and `%AsyncIteratorPrototype%[@@asyncDispose]`, an async function.

`builtins/proxy.ts` holds a Proxy's internal methods (ECMA-262 10.5), and `builtins/object.ts`
dispatches every internal method on whether its object is a Proxy and builds the Object and Reflect
functions on them. A trap is read from its handler by an ordinary Get, so a handler that is a Proxy
or a trap that is a getter runs as guest code; with no trap the target's own internal method runs,
which may be a Proxy's in turn; every invariant is checked through the same methods. Any object may
be a target. An object that is not a Proxy answers through the privileged intrinsic
`ordinary_operation(operation, object, a, b)`: its internal method as the Reflect native that
answers it runs in C, and three reads that skip the descriptors when no guest code would run (a
property read and `in`, which answer the object itself when a getter or a Proxy is in the way, and
the own property a Proxy's invariant checks, undefined unless it is not configurable).
`proxy_target` and `proxy_handler` read a Proxy's slots (undefined for any other value, null for a
revoked proxy's handler).

Guest code reaches them in two ways. A property read, write or `in` on a Proxy (or on an object
whose chain meets one) plans a call of `proxyGetValue`, `proxyAssign` or `proxyHasKey`, which
`ta_complete_access` enters as it enters a trap; `delete` calls `proxyDeleteKey`. An Object or
Reflect native whose receiver, argument or argument's chain is a Proxy runs its function of
`builtins/object.ts` instead (`ta_builtin_routes` in `native.c`); for an object that is not a Proxy
the native's C answers as before. `instanceof` whose walk meets a Proxy, or whose prototype is read
through a getter or a Proxy, calls `objHasInstance`.

A callable Proxy whose trap the call cannot read in C (a handler that is a Proxy, a trap that is a
getter, a construct trap that is a built-in, a get trap that reads the new target's prototype) is
called through `proxyCall` or `proxyConstruct`. `Object.prototype.toString` whose `this` is a Proxy
or inherits from one is `objToString`, which takes an ordinary object's builtin tag from
`ordinary_operation` and reads `@@toStringTag` through the chain. ToPrimitive of a Proxy or a module
namespace runs in the coercion driver, whose property reads run the traps or read the exports; a
namespace met on another object's chain answers that object's reads and `in` by its exports.

`objCopy` is CopyDataProperties (7.3.25): an object spread of a Proxy, and an object rest whose
source is a Proxy, holds a getter or is a module namespace, call it, so the traps and getters run in
the order ECMA-262 gives. A spread's call returns with `TA_RETURN_DISCARD`, which leaves the target
below it as the intrinsic's result. `objCommitDescriptors` defines the rows of a descriptor log
(Object.defineProperties, Object.create's properties, a class field) when the target is a Proxy or
an array's `length` is given an object, whose ArraySetLength converts it twice.

## The Web platform's built-ins in bytecode

`EventTarget.prototype.dispatchEvent` and `AbortController.prototype.abort` run their listeners in
`builtins/web.ts` (`webDispatch`, `webAbort`). An abort aborts
the signal and its dependent signals (`AbortSignal.any`) in C (`web_abort`), then dispatches a new
trusted abort event at each, the signal first. A target's state is an internal array whose first
element is its listener list, each listener an array of its type, callback, flags and signal. The
list is replaced, never changed in place, so the list a dispatch holds is the DOM standard's clone:
a listener added during the dispatch is not called, and one removed carries the removed flag.

- `src/events.c` checks the receiver and the event, and answers at once when the target has no
  listener. `web_event_begin` sets the event's target, current target and phase (an
  InvalidStateError DOMException for an event being dispatched or not initialized) and hands out the
  list; `web_event_end` clears them and answers whether the event was not cancelled.
- `web_listener` decides each listener's step for the pass over the capture listeners, then the
  others: skip it (removed, its signal aborted, another type), stop (`stopImmediatePropagation`), or
  call it, a `once` listener removed first. A function is called with the target as this; an
  object's `handleEvent` is read and called with the object as this. `web_called` cancels the event
  for an event handler (`onabort`) that returned false, and clears the passive flag.
- A listener's exception does not stop the dispatch: the first is thrown at the end, since no host
  reports it.

`Headers.prototype.forEach` and `URLSearchParams.prototype.forEach` call back from `webForEach`, which
reads each pair as the list is at that step (`web_pair`).

A Web native that meets guest code while it reads an argument (a dictionary member that is a getter,
a record with an accessor, an iterable other than an array, a Proxy) refuses in C; the run loop then
enters `webNormalize` with the call's kind (`ta_web_kind` in `src/events.c`), which converts that
argument as WebIDL does (a dictionary into an object of data properties, a sequence or a record into
an array of pairs) and calls the native again over it (`web_call`). These are new Headers, new
URLSearchParams, new Event and MessageEvent, new Request and Response, new TextDecoder and its
decode's options, addEventListener's and removeEventListener's options, and `AbortSignal.any`.
`Response.json` serializes its data with `JSON.stringify` there, so a `toJSON` or a getter runs.
`structuredClone` walks the value in `webClone`, reading an object's members with Get; C clones what
has no members to read (`web_clone_single`) and keeps the transfer list's copies in the walk's memory.
Blob, FormData, ReadableStream and IDNA stay refused.

## ShadowRealm in bytecode

ShadowRealm.prototype's `evaluate` and `importValue` and a WrappedFunction's call are built-ins in
bytecode (`builtins/shadow-realm.ts`); `src/shadow-realm.c` checks the receiver and enters them, and
keeps their leaves, the privileged intrinsics `sr_*` of the block 512 to 575. `sr_eval` compiles a
source in a realm as eval code, or as a module whose result is its exports record, and starts its run
as a call of the built-in's frame, so the evaluation's throw is an ordinary exception there; a source
that does not compile marks the array it is given, so that the caller's SyntaxError passes while every
other abrupt completion becomes a TypeError of the caller's realm (`sr_error`). GetWrappedValue reads a
callable's length and name as ordinary property reads (a getter or a proxy's trap is a call), and
`sr_wrap` makes the WrappedFunction in the receiving realm. `importValue`'s outcome settles a promise
of the caller's realm (`sr_settle`). `prom_static` gives the built-ins a static function such as
`Reflect.apply` that a program cannot replace.

## The RegExp protocol in bytecode

`builtins/regexp-protocol.ts` runs `RegExp.prototype[Symbol.search]`, `[Symbol.match]`,
`[Symbol.replace]`, `[Symbol.split]` and `[Symbol.matchAll]`, the `flags` getter,
`%RegExpStringIteratorPrototype%.next`, `String.prototype.match`, `matchAll` and `search`, and
`RegExp(pattern, flags)`, called on a receiver whose steps run guest code. A receiver whose steps C
answers runs in C (`ta_regexp_protocol_plain`): a RegExp whose `exec` is the built-in one, where
`flags`, the flag getters and `@@match` are not guest accessors (looked up only once a guest
accessor exists), and, for split and matchAll, whose SpeciesConstructor is `%RegExp%` by plain
reads. The flags getter takes the bytecode path for a Proxy, or once a guest accessor exists; an
iterator's next when its matcher is not such a RegExp or its `lastIndex` is an object or an
accessor. `RegExp(pattern, flags)`, called or constructed with RegExp itself as the new target,
takes it for an object pattern that is not a RegExp, an object flags, or any object pattern once a
guest accessor exists. `ta_call_native` makes the choice and starts the entry point
(`rxSearch`, `rxMatch`, `rxReplace`, `rxSplit`, `rxMatchAll`, `rxFlags`, `rxIteratorNext`,
`rxStringProtocol`, `rxConstruct`) with `ta_call_builtin_bc`.

The entry points follow the specification's steps as ordinary property reads, writes, calls and
constructions, so a custom `exec`, a getter, a Proxy's trap or a species constructor runs where the
specification runs it. They read no global a program can replace: the strings they cut and the code
units they read come from leaf intrinsics, and the results are built with `defineResult`. The leaves
are dispatched by `ta_regexp_leaf` (`src/builtin-regexp.c`):

- `regexp_compose` composes GetSubstitution's text in C;
- `regexp_substring(text, start, end)` and `regexp_code_unit(text, i)` cut a string and read a code
  unit (-1 out of range);
- `regexp_string_iterator(matcher, S, bits)` makes a RegExp String Iterator, and
  `regexp_iterator(it, op, _)` reads its matcher, string and flags (op 0, undefined once done),
  marks it done (op 1) or marks its next step the last (op 2);
- `regexp_original(value, which)` reads a RegExp's original source (0) or flags (1), undefined for
  a value that is not a RegExp.

A for-of or a spread over a RegExp String Iterator whose matcher has a custom `exec` is still
refused: the iteration step (`TA_BC_ITER_STEP`) answers in C and has no way to start bytecode.

## What a new driver needs

1. A kind in `ta_driver_kind` and its steps in `ta_driver_kinds`.
2. Its operands' layout and its steps, each ending in a request, a return or a throw.
3. A start: the native that needs guest code calls `ta_driver_start` and returns; it sets no flag
   on the top frame afterwards, since the start's spec carries them.
4. A step never calls a native that can pause (a regular expression match): such work is a
   request of its own.
