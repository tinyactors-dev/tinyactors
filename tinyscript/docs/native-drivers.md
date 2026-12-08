# Native drivers

A built-in that has to call arbitrary guest code (a promise reaction's handler, an array callback, a getter,
a reviver) cannot call it from C and continue (`d-native-reentry`). Guest code runs in the interpreter's run loop, which
returns to the host whenever a run's fuel is spent, an effect needs the host, or a generator
yields, and no C frame may stay below a guest frame across those returns. A native driver is how
such a built-in is written in C anyway: a state machine whose state is a frame's locals on the
interpreter's explicit `ta_frame` stack. A step returns to the interpreter with the request it
needs, and the interpreter resumes the driver with the request's result or exception at a later
step of its run loop.

For hot callback loops whose guest callback is a simple loop-free `fast_entry` function, a driver
may also pair a transactional fast path (`ta_visit_fast` in `src/visit.c`) that executes the
callback synchronously with `ta_cell_undo_log` rollback and bails cleanly to the resumable driver
at the exact same index on throw, fuel exhaustion, or bailout.

The mechanism is in `src/driver.c`; its first user is the promise job loop (`ta_promise_jobs` in
`src/promise.c`).

## The driver frame

Every driver runs in a frame whose function is `ta_driver_function`, one prepared function shared
by every executor and module. It has five instructions:

| Instruction | What it is |
|---|---|
| 0 | `try_table` to 3; its one handler catches everything and continues at 3 |
| 1 | never runs |
| 2 | *returned*: the outstanding request's result is on the value stack |
| 3 | *threw*: the outstanding request threw; the exception is on the value stack |
| 4 | *continue*: no request; the next step runs |

Instructions 2 to 4 are `unreachable`s that `ta_unreachable` recognizes as the driver's (before
the linked bridge's) and hands to `ta_driver_resume`.

One rule keeps the catch-all honest: **the frame's position is 2 exactly while a request is
outstanding, and 4 otherwise.** The handler covers only position 2, so it catches what a request
throws and never an error a step raises itself. The unwinder gives the driver's handler the thrown
value on the value stack, as it gives a tagged catch its payload, so a collection while the run is
paused between the unwind and the resume finds it there (the executor's thrown value is no root).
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
is back at the frame's base and the position is 4. A step does bounded work and ends in exactly one
of these:

- **A request.** `ta_driver_call` calls a value with a receiver and arguments through the
  interpreter's generic call (`ta_call_native`). `ta_driver_await` marks a request the kind starts
  itself: a guest body's frame, or a pending error the run loop answers on the stack (the promise
  job take). Both record the step that takes the outcome and set the position to 2. If the request
  starts a frame, the run loop goes on in it; if it finishes at once, its result is on the stack and
  instruction 2 resumes the driver at the run loop's next step, for one unit of fuel.
- **A return.** `ta_driver_return` gives the driver's value to its caller as a frame's return
  does (`ta_leave_frame`), with the frame's truth conversion and return mode, and at the bottom of
  the stack ends the export or the job drain.
- **A throw.** `ta_driver_throw` pops the frame and throws the value.

A driver never resumes synchronously: a request that finishes at once still returns to the run
loop, so no C loop or C recursion grows with the number of native callees, and every step is
charged fuel. A run can therefore pause between any two steps of a driver, its frame on the stack,
and resume after a park, a yield or an effect as any frame does. Snapshots and hibernation are
taken only between calls, when there are no frames.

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

## CopyDataProperties

The kind `TA_DRIVER_COPY` (`ta_copy_steps` in `src/own-property.c`) copies a source's own
enumerable properties onto a target. An object spread of a proxy starts it, and so does the
hidden native `OBJECT_REST` (an object rest pattern) when its source is a proxy, holds a getter or
is a module namespace. Its requests are `Reflect.ownKeys`, then per key
`Object.getOwnPropertyDescriptor` and, for an enumerable property, `Reflect.get`, so a proxy's
traps and a getter run as guest calls in the order ECMA-262 gives. A rest's excluded keys are
skipped before either request. The operands are the source, the target, the excluded keys, the
listed keys, the next index and the key being copied. Object.assign with a proxy among its sources runs
the same steps as the kind `TA_DRIVER_ASSIGN`: its third operand holds the sources and its seventh the
next one, and it writes each value with `Reflect.set`, a TypeError where that answers false. A spread's driver returns with
`TA_RETURN_SPREAD`, which leaves the target below it as the intrinsic's result.

## Array's callback methods

The driver kind `TA_DRIVER_VISIT` (`src/visit.c`) runs `forEach`, `map`, `filter`, `some`, `every`,
`find`, `findLast`, `findIndex`, `findLastIndex`, `reduce` and `reduceRight` over an array receiver.
`ta_call_native` starts it for a call of one of them on an array, or on an ordinary object whose
`length` is a data property holding a primitive, read and converted in C. Any other receiver (a
Proxy, a String object, a function, an object whose length is a getter or an object) starts at
LengthOfArrayLike as steps: `length` read with `ta_driver_get`, an object's ToNumber a request of
`Number`, then the callback's check, then for `map`, `filter` and `flatMap` ArraySpeciesCreate, a
proxy's IsArray a request of `Array.isArray`. Its elements are read as requests: `Reflect.has`,
then `Reflect.get` for a present index (the `find` methods `Reflect.get` every index), so a proxy's
traps run in the order the specification gives. This visit runs as the kind
`TA_DRIVER_VISIT_ARRAYLIKE`, with the same steps: a typed array given to an Array method is read
there as an array-like, an index past a shrunk buffer's end absent, where %TypedArray%'s methods
(the kind `TA_DRIVER_VISIT`) read every index below the length.

`map`, `filter` and `flatMap` make their result by ArraySpeciesCreate. When the receiver is no
array, or an array whose `constructor` and `%Array%[@@species]` are the built-in ones by plain
reads, the result is an array made in C (`map` past 2^32 - 1 elements is a RangeError, after the
callback's check). Otherwise the driver's first steps read `constructor` and its `@@species` with
`ta_driver_get` (a getter or a proxy is a request, null species is undefined): undefined or
`%Array%` makes the array in C, any other constructor is constructed with the length (`map`) or 0
as a request, and a primitive result leaves its new object. That result A is kept in a species
box, an internal array `[A, to]` with a null prototype, in the result operand: each write is
CreateDataPropertyOrThrow on A in C, a refusal a TypeError, `filter` and `flatMap` appending at
`to`, and a proxy A refused by name.

Its operands are the receiver, the callback, `thisArg` (a reduce's accumulator), the length read
once at the start, the index, the result (a reduce's flag for whether it has an accumulator) and
the current element's value. The step word holds the method's visitor mode above its phase.

The loop, the element reads and the result's writes are C. Each element is one step:

- A dense element is read directly. A hole reads the prototype chain, and an absent index is
  skipped, except by the `find` methods, which read every index as undefined. At most 256 absent
  indices are skipped in one step, so a sparse array's scan is charged fuel too.
- An element that is an accessor makes a request of its own: its getter's call, with the array as
  the receiver.
- The callback's call is a request, with `(value, index, array)` and `thisArg`, or a reduce's
  `(accumulator, value, index, array)`.
- Its result is taken at the next step: `map` defines it at the index, `filter` appends the
  element when it is truthy, `some`, `every` and the `find` methods may return at once, and a
  reduce keeps it as its accumulator.

A callback that throws throws out of the method.

`flatMap` is the mode `TA_VISIT_FLATMAP` of the same kind, for the same receivers, with the
ArraySpeciesCreate steps above. Each callback result that is an array (IsArray, so a proxy of one too) is spread
into the result at depth one: a dense array without holes or accessors of at most 256 elements is
copied in one step, any other is read an index per step, a hole's chain in C and a getter as a
request. The value holds the spread array, its next index and its length, read once as a request when
it is guest code. A proxy is read through its traps: the handler's `has` is read and called with the
target and the index as a String (its invariants are not checked), and a present index is read with
`Reflect.get`. A proxy without a `has` trap whose target is a proxy again asks that target with
`Reflect.has`, a request.

## Typed arrays' callback methods

%TypedArray%.prototype's `every`, `filter`, `find`, `findIndex`, `findLast`, `findLastIndex`,
`forEach`, `map`, `reduce`, `reduceRight` and `some` run on the same kind, `TA_DRIVER_VISIT`, with
the same operands; the receiver being a typed array selects their semantics (Array's methods never
drive one). The receiver is validated first (a TypeError for another value or a detached buffer),
then the callback. Every index below the length read at the start is visited, and its Get is
undefined once the buffer is detached. `map` makes its result before the loop and `filter` after it,
with the kept elements' count, by TypedArraySpeciesCreate as steps: the constructor's read, its
`@@species`' read and a species constructor's construction are requests when they are guest code;
the intrinsic `%TypedArray%[@@species]` answers in C, and the default constructor makes the result
in C. The result of a species constructor must be a typed array, not detached, at least as long as
asked, and of the receiver's content type. A mapped value is stored with the element type's
conversion; one whose conversion needs guest code is refused.

`%TypedArray%.from(source, mapfn, thisArg)` is the mode `TA_VISIT_FROM` of the kind: it reads
`source[@@iterator]` (a getter is a request), collects an iterable's values with the iteration
driver below as a request (a dense array or a typed array whose iteration is the intrinsic one is
read in place), or takes an array-like source as it is; makes the target with `this`, in C for an
intrinsic constructor and by a construction request otherwise; then calls `mapfn(value, index)`
per element and stores each result. With no `mapfn`, an intrinsic constructor and a source that is
no other iterable, the native copies it at once.

`URLSearchParams.prototype.forEach(callback, thisArg)` is the mode `TA_VISIT_PARAMS` of the kind:
it reads the URLSearchParams' list again at each index, so a pair appended during the loop is
visited and one removed is not, and calls `callback(value, name, params)` with `thisArg` as a
request per pair.

`Map.prototype.forEach` and `Set.prototype.forEach` are the mode `TA_VISIT_COLLECTION`. The
collection (a subclass instance's boxed one) is the result operand, and the cursor of its ordered
table (the insertion ordinal after the last entry visited and the slot hint) is held in k and len,
so each step reads the table again: an entry added during the walk is visited, one deleted is
not. Each entry calls `callback(value, key, receiver)` with `thisArg` (a Set passes the value as
both), as a request, or at once in the step when the callback is a pure register block that runs
fast (`ta_run_fast_function`), until it bails or the fuel is low.

`Map.prototype.getOrInsertComputed` and `WeakMap.prototype.getOrInsertComputed` are the mode
`TA_VISIT_COMPUTE`. The start checks the receiver, a WeakMap's key (an object or a symbol not in
the registry), then the callback, and reads -0 as +0. A present key's value is answered with no
driver; for a missing key the callback runs at once when it runs fast, else the driver's one
request is `callback(key)`. Its value is then stored for the key, overwriting an entry the callback
added, and returned.

## The iteration driver

The kind `TA_DRIVER_ITERATE` (`src/visit.c`) is GetIterator, IteratorStepValue and IteratorClose as
steps, for a built-in that takes an iterable. Its modes:

- `COLLECT` returns an array of the values (IteratorToList), for a driver that asks for it as a
  request (`%TypedArray%.from`);
- `TYPED` makes a typed array of the values with the element type and prototype it was given:
  `new Int8Array(iterable)` and the others, for an object with an `@@iterator` other than an array,
  a typed array or an ArrayBuffer;
- `SET` and `MAP` read the target's `add` or `set` and call it per value, or per entry with the
  entry's `0` and `1`: `new Set`, `new Map`, `new WeakSet` and `new WeakMap` of an iterable the
  native construction does not take (anything but an array, a collection of the same kind or a
  string for a Set; a weak collection always iterates), or when the collection's prototype has an
  adder of its own (a subclass's `add`, a patched `Map.prototype.set`). The collection is made
  first, empty, as the native makes it. When the adder is the intrinsic one and the target a plain
  Set or Map, a value is added in C (-0 as +0), and a built-in iterable is stepped in C, 256 values
  a step (`TA_ITERATE_NATIVE_STEP`); an entry that is not an array takes the general entry phases.
- `FOREACH`, `SOME`, `EVERY`, `FIND` and `REDUCE` are Iterator.prototype's eager methods, and
  `toArray` is `COLLECT`: they start from the receiver as an iterator record (GetIteratorDirect,
  which reads its `next` once), call the callback with each value and a counter, and close the
  iterator with a normal completion when `some`, `every` or `find` answers early (its `return`'s
  throw is thrown, and a result that is not an object is a TypeError);
- `HELPER_MAKE` is `map`, `filter`, `take`, `drop` and `flatMap`: it reads `next` and makes an
  iterator helper, a boxed record over %IteratorHelperPrototype% whose primitive is an array of
  its state (the underlying iterator and next method, the callback or the limit, the counter, the
  kind, the generator state, and a `flatMap`'s inner iterator). The helper's `next` and `return`
  run the `HELPER_*` modes from the state: one value yielded per call, `take` closing the
  underlying iterator at its limit, `flatMap` stepping its inner iterator (GetIteratorFlattenable,
  primitives rejected) before the underlying one, and `return` closing the inner iterator, then the
  underlying one. A helper is running while its step runs (a `next` then is a TypeError), and
  completed once it is done or anything in it throws;
- `FROM` is `Iterator.from`: GetIteratorFlattenable (an object without `@@iterator` is its own
  iterator), then the iterator itself when it inherits from `Iterator.prototype`, or a wrapper over
  %WrapForValidIteratorPrototype% (a helper record of the kind `WRAP`), whose `next` and `return`
  run `WRAP_NEXT` and `WRAP_RETURN`: the iterator's `next` called and its result returned as it is,
  and its `return` called, or `{ value: undefined, done: true }` when it has none;
- `Iterator.concat` reads each item's `@@iterator` at once and makes a helper of the kind `CONCAT`
  with no underlying iterator: its `next` steps each item's iterator in turn with the `flatMap`
  inner-iterator phases, and its `return` closes the current one;
- an argument that is refused (a callback that is not callable, a limit that is NaN or negative)
  starts the driver at a phase that closes the receiver with the error, before `next` is read;
- `PARAMS` collects the values as `COLLECT` does, then makes a URLSearchParams of the list with the
  new target it was given: `new URLSearchParams(iterable)` for an object with an `@@iterator` other
  than an array, a URL or a URLSearchParams. Each pair must be an array of two.
- `GROUP_OBJECT` and `GROUP_MAP` are `Object.groupBy` and `Map.groupBy`: the target, an object with
  a null prototype or a new Map, is made before the walk; the callback is called with each value
  and a counter, and the value is appended to its key's group, an array made in C when the key has
  none (a Map's key `-0` as `+0`). An object key of `Object.groupBy` is converted by a request,
  `String(key)`; what it or the callback throws closes the iterator.
- `ARRAY_FROM` is `Array.from` whenever it needs guest code: a mapping function, items that are an
  ordinary object (a guest `@@iterator` or an array-like), an element that may be a getter, or a
  `this` that is a constructor (which makes the result, with the length for an array-like, each
  value defined with CreateDataPropertyOrThrow and `length` set last, a setter as a request). With
  no constructor the result is an array made in C. Items whose `@@iterator` is the built-in one (an
  array, a string, a Map, a Set or one of their iterators) are stepped in C, each step reading the
  items as they are then, and an array-like is read index by index; each mapping call is a request,
  or runs in the step when the mapping function is a pure register block (`ta_run_fast_function`).
  A step reads at most 256 values, so the run loop's safe points come between them. Items that
  are a Proxy are unsupported.
- `SUM` is `Math.sumPrecise`: each value must be a Number, else a TypeError closes the iterator,
  and is added exactly in C (Shewchuk's non-overlapping partials, kept in an internal array in the
  target operand, with a count of overflows past 2^1024); the iterator's end rounds the partials
  once. Items whose iteration is built in are stepped in C, 256 values a step.

Each property read (`@@iterator`, `next`, `done`, `value`, an entry's `0` and `1`, `return`, the
adder) is a plain read in C when the object is an ordinary one and the property is data, a getter's
call when it is an accessor, and `Reflect.get` for a proxy or an exotic object (`ta_driver_get`);
the calls of the iterator method, `next` and the adder are requests. Each value costs at least
`next`'s call, so no step loops over the iterable (but the C stepping of `ARRAY_FROM`, `SET` and `MAP`, 256 values a step). What the adder throws, an entry that is not an
object and what reading an entry throws close the iterator: its `return` is read and called, what
either throws is dropped, and the original exception is thrown. What the iterator's own methods
throw is thrown as it is.

The operands: the iterable, then the iterator; the next method (before the start, an iterator
method the caller already read); the target (the list or the collection); the adder (`TYPED`: the
element type); the iteration result, then the entry; the entry's key (`TYPED`: the prototype); and
the exception a close rethrows.

## The sort driver

The kind `TA_DRIVER_SORT` (`src/visit.c`) sorts with a callable comparator: %TypedArray%.prototype's
`sort` and `toSorted`, and Array.prototype's `sort` and `toSorted`. A plain array (no getter among
its elements or holes, not a proxy, a writable length) is read in C before the driver starts. Any
other receiver, after ToObject, is read as the driver's first steps: LengthOfArrayLike (the Get with
`ta_driver_get`, an object's ToNumber a request of `Number`; `toSorted`'s ArrayCreate refuses a length
past 2^32 - 1), then each index's HasProperty for `sort` and Get, a getter a request, an exotic
object's (a proxy, a String object, a typed array, a function) `Reflect.has` and `Reflect.get`
requests; `sort` of such a receiver (the mode `TA_SORT_ARRAYLIKE`) writes back with `Reflect.set` and
deletes the indices past its values with `Reflect.deleteProperty`, one request per index, a false
answer a TypeError; for a proxy these requests run its `set` and `deleteProperty` traps, and a
falsish trap result is the same TypeError. `sort` of a proxy without a comparator compares here too,
by the code units of each value's ToString (a symbol is a TypeError). The values are read first (a typed array's every element; an array's present elements for `sort`, every
index for `toSorted`, its undefined values counted apart), then merged bottom-up, which is stable:
each comparison is the comparator's call with `(x, y)` and `undefined` as `this`, a request, or a
transactional fast call when the comparator is a loop-free `fast_entry` function. Its answer is
converted by ToNumber, NaN as +0, and the right value goes first when it is above 0. A copy without a
comparison costs a step for at most 256 of them. At the end the values are written once: into the
typed array (nothing for a detached one), its new copy, the array, or its new copy, followed for an
array by its undefined values and, for `sort`, the deletion of the indices past them. A comparator
that throws throws out of the method, and the receiver is left as it was.

The operands: the object written (for an array, `[the array, its length, the count of undefined
values]`), the comparator, the array merged from, the array merged into, the width of the runs and
the two runs' cursors.

`%TypedArray%.prototype.slice` with a species of its own is the visit driver's mode `TA_VISIT_SLICE`:
the range is computed in C, the result made by TypedArraySpeciesCreate as for `map`, then the
elements read and set one by one (a TypeError when the receiver's buffer was detached meanwhile).
With the intrinsic species the native copies the bytes.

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
(`ta_native_restartable`), as Date's constructor and setters, the RegExp methods and every Temporal
native are. While such a native's C call runs, `state->replay` points to its journal. A conversion
that needs guest code (`ta_primitive_by_methods`: a valueOf, toString or @@toPrimitive of the
program's, or a getter for one) takes the primitive the journal logged at its cursor, or, past the
last, asks for the next and unwinds the native, which has changed nothing yet. `ta_call_native` then
starts the driver, which runs ToPrimitive on guest frames, logs the object and its primitive, and
calls the native again from the start; the journal answers its conversions in order, so the same
object passed twice converts twice, and a throw stops the conversions after it. A retry that asks for
another conversion continues the same driver. A native marked restartable must make no observable
change before its last conversion.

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

## The listing driver

The kind `TA_DRIVER_LISTING` (`src/listing.c`) lists a proxy's own properties: `Reflect.ownKeys`,
`Object.getOwnPropertyDescriptor` and `Reflect.getOwnPropertyDescriptor`, and `Object.keys`, `values`,
`entries`, `getOwnPropertyNames`, `getOwnPropertySymbols` and `getOwnPropertyDescriptors`.

- `ownKeys` reads the handler's trap with `ta_driver_get` and calls it with the target, a request;
  with no trap, the target's keys are listed in C. The answer must be an object, read as
  CreateListFromArrayLike: its length, then each element, a request where guest code can run. Each
  must be a String or a Symbol, and none twice. The checks against the target run in C: every
  non-configurable key of the target is listed, and for a non-extensible target exactly its keys.
- `getOwnPropertyDescriptor` reads and calls its trap the same way, with the target and the key
  (converted to a property key first: a primitive in C, an object as a `String(key)` request, before
  the proxy's revocation is checked); with no trap, the target's descriptor is made
  in C. An undefined answer is checked against the target's property. An object answer is read as
  ToPropertyDescriptor, `enumerable`, `configurable`, `value`, `writable`, `get` and `set` in that
  order: a plain object's fields in C (a getter's call a request), any other object's with
  `Reflect.has` and `Reflect.get` requests. The descriptor is completed, checked for compatibility
  with the target's in C, and returned as a new object.
- The other listings request `Reflect.ownKeys` of the proxy, then each string key's (every key's,
  for `getOwnPropertyDescriptors`) `Reflect.getOwnPropertyDescriptor`, and `Reflect.get` of an
  enumerable key for `values` and `entries`. Each of the first two is a listing driver of its own,
  so the traps run in the specification's order.

Every listing of a proxy runs here; `for-in` over a proxy lists its names through it too. Its operands: the proxy, the key,
the kind, the trap's answer (the composed listings: every key), the next index, the result being
made (a descriptor's fields, present or not, while they are read), and the answer's length.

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
`shift`, `push`, `includes`, `indexOf`, `lastIndexOf`, `join` and `toString` run in the array native
unless the receiver is a Proxy, a getter is on the way (an index accessor on the receiver or its
chain, a `length` getter), or `join` meets an element whose ToString is the program's
(`src/array-guest.c` decides). Then they are `arrElements` in `builtins/array.ts`, each in its
specification's order of LengthOfArrayLike, the arguments' ToIntegerOrInfinity, HasProperty, Get,
Set and DeletePropertyOrThrow. A list of locales that is a Proxy, given to an Intl constructor or
method, is copied by `arrLocales` before the native takes it. A typed array's fill from an array-like
whose element's Get or conversion is guest code finishes in `taFill` (`builtins/typed-array.ts`).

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

## Built-ins in bytecode

A reentrant built-in can instead be written in TypeScript under `builtins/NAME.ts`. The build
compiles every such file ahead of time (`tools/compile-builtins.c`) into one read-only module,
`ta_builtins_module`, and a native enters one of its exported functions with
`ta_call_builtin_bc`: a bridge frame keeps the running module and realm, and the built-in runs as
an ordinary frame of register code, so its getters, traps and callbacks are ordinary calls, and
fuel, host effects, collections and hibernation work in it as in any guest code. Its sources call
privileged intrinsics by name and read no global (they cannot see a program's replaced members).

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
the native's C answers as before.

## The events driver

The kind `TA_DRIVER_EVENTS` (`src/events.c`) dispatches an event at an EventTarget: for
`EventTarget.prototype.dispatchEvent`, and for `AbortController.prototype.abort`, which aborts the
signal and its dependent signals (`AbortSignal.any`) and dispatches a new trusted abort event at
each of them that has listeners, the signal first, one dispatch after another. A target's state is an internal array whose
first element is its listener list, each listener an array of its type, callback, flags and signal.
The list is replaced, never changed in place, so the list the driver holds is the DOM standard's
clone: a listener added during the dispatch is not called, and one removed carries the removed
flag, which the driver checks. A listener whose signal is aborted counts as removed.

- The start checks the receiver and the event (an InvalidStateError DOMException for an event being
  dispatched or not initialized), sets the event's target, current target and phase, and answers
  at once when the target has no listener.
- Each step takes the next live listener of the event's type: the capture listeners in a first
  pass, the others in a second. A `once` listener is removed before its call. A function is called
  with the target as this; for an object, `handleEvent` is read with `ta_driver_get` and called
  with the object as this. An event handler (`onabort`) whose call returns false cancels the event.
- `stopImmediatePropagation` ends the dispatch after the call that set it. At the end the event's
  phase and current target are cleared and dispatchEvent returns whether it was not cancelled.
- A listener's exception does not stop the dispatch: the first is kept and thrown at the end, since
  no host reports it.

Its operands: the target, the event, the list it holds, the next listener's index, the mode (the
second pass; an abort's dispatch, which returns undefined; whether a listener threw; the position
in the abort's queue), the abort's queue of signals, and the first error a listener threw.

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

## The RegExp driver

The kind `TA_DRIVER_REGEXP` (`src/regexp-protocol.c`) runs `RegExp.prototype[Symbol.search]`,
`[Symbol.match]`, `[Symbol.replace]`, `[Symbol.split]` and `[Symbol.matchAll]`, the `flags` getter,
and `%RegExpStringIteratorPrototype%.next`, called on a receiver whose steps run guest code. A
receiver whose steps C answers runs in C as before (`ta_regexp_protocol_plain`): a RegExp whose
`exec` is the built-in one, where `flags`, the flag getters and `@@match` are not guest accessors
(looked up only once a guest accessor exists), and, for split and matchAll, whose
SpeciesConstructor is `%RegExp%` by plain reads. The flags getter takes
the driver for a Proxy, or once a guest accessor exists; an iterator's next when its matcher is not
such a RegExp or its `lastIndex` is an object or an accessor. `RegExp(pattern, flags)`, called or
constructed with RegExp itself as the new target, takes it for an object pattern that is not a
RegExp, an object flags, or any object pattern once a guest accessor exists: IsRegExp reads
`@@match`, then `constructor` (a call with no flags), `source` and `flags` as the specification
does, ToString's each, and calls RegExp with the two strings, which C answers.

The steps follow the specification's: each Get is a `ta_driver_get` step, a built-in getter of
`RegExp.prototype` (`flags`, a flag) a request of its native, so `flags` on such a receiver starts
the driver again; each Set of `lastIndex` is a request of `Reflect.set`, false a TypeError;
RegExpExec reads `exec` and calls it, or the built-in exec when it is not callable, and refuses a
result that is neither an object nor null; ToString and ToNumber of an object are requests of
`String` and `Number`; SpeciesConstructor reads `constructor` and its `@@species`, and its
Construct is a request. replace collects the results first, then reads each one's length, matched
text, index, captures and groups, and calls a replacement function through
`Function.prototype.apply`, or reads each `$<name>` of the template from the groups in order
before it composes GetSubstitution's text in C. The strings and the result arrays are made in C.

Its operands: R (split's splitter once constructed), S, and each method's own: search's first
lastIndex and exec's result; match's array and whether matching is full Unicode; split's array, an
internal array of its numbers (the limit, full Unicode, p, q, the capture and the number of
captures), the constructor then the match, and the flags; matchAll's constructor then matcher, and
the flags; replace's template, its numbers (whether it is global, full Unicode, the result being
replaced, nextSourcePosition, the number of captures, the capture being read, the position, the
groups and where the template's scan goes on), the results, the replaced parts and the current
result's captures; the iterator's iterator and match; RegExp's pattern and flags, whether it is
constructed, whether the pattern is a RegExp by IsRegExp, then P and F; the flags getter's letters and the next flag
getter. The step word holds the method, the phase, and for the shared steps (a Set, RegExpExec) the
phase they go on at.

## What a new driver needs

1. A kind in `ta_driver_kind` and its steps in `ta_driver_kinds`.
2. Its operands' layout and its steps, each ending in a request, a return or a throw.
3. A start: the native that needs guest code calls `ta_driver_start` and returns; it sets no flag
   on the top frame afterwards, since the start's spec carries them.
4. A step never calls a native that can pause (a regular expression match): such work is a
   request of its own.
