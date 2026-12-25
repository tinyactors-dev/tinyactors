#!/usr/bin/env python3
# uv run --with wasmtime tests/wasm-host/wasmtime-run.py [--host-replies DIR] RUNTIME.wasm MODULE.wasm (or MERGED.wasm, which
# tinyscript compile --link wrote): runs a --target
# wasm-host module's main on Wasmtime against tinyscript-runtime.wasm, as tests/wasm-host/run.mjs runs
# it on Node.js (docs/wasm-host.md): console output, then main's result as tinyscript run prints it.
import decimal
import json
import math
import os
import random
import struct
import sys
import threading
import time

import wasmtime

STATUS = ['OK', 'INVALID', 'UNSUPPORTED', 'LIMIT', 'TRAP', 'YIELD', 'EFFECT', 'DONE', 'SUSPENDED', 'THROWN', 'NOTIFY', 'WAITING']


def decode_cbor(data):
    """CBOR as the runtime writes a result (ta_tinyscript_read_result_cbor)."""
    at = 0

    def length(info):
        nonlocal at
        if info < 24:
            return info
        size = {24: 1, 25: 2, 26: 4, 27: 8}[info]
        value = int.from_bytes(data[at:at + size], 'big')
        at += size
        return value

    def item():
        nonlocal at
        head = data[at]
        at += 1
        major, info = head >> 5, head & 31
        if major == 0:
            return length(info)
        if major == 1:
            return -1 - length(info)
        if major in (2, 3):
            n = length(info)
            chunk = bytes(data[at:at + n])
            at += n
            return chunk if major == 2 else chunk.decode()
        if major == 4:
            return [item() for _ in range(length(info))]
        if major == 5:
            result = {}
            for _ in range(length(info)):
                key = item()
                result[key] = item()
            return result
        if major == 6:
            tag, value = length(info), item()
            if tag in (2, 3):
                n = int.from_bytes(value, 'big')
                return n if tag == 2 else -1 - n
            return value
        simple = {20: False, 21: True, 22: None, 23: Undefined}
        if info in simple:
            return simple[info]
        size, form = {25: (2, '>e'), 26: (4, '>f'), 27: (8, '>d')}[info]
        value = struct.unpack(form, bytes(data[at:at + size]))[0]
        at += size
        return value

    return item()


class Undefined:
    pass


def encode_cbor(value):
    """The CBOR of a reply: [2, id, value], value null, a boolean, a number, text, an array or a map
    (a JSON file's, its keys in the file's order)."""
    out = bytearray()

    def head(major, n):
        if n < 24:
            out.append((major << 5) | n)
        else:
            for info, size in ((24, 1), (25, 2), (26, 4), (27, 8)):
                if n < 256 ** size:
                    out.append((major << 5) | info)
                    out.extend(n.to_bytes(size, 'big'))
                    return

    def item(v):
        if v is Undefined:
            out.append(0xf7)
        elif v is None:
            out.append(0xf6)
        elif v is True or v is False:
            out.append(0xf5 if v else 0xf4)
        elif isinstance(v, str):
            encoded = v.encode()
            head(3, len(encoded))
            out.extend(encoded)
        elif isinstance(v, list):
            head(4, len(v))
            for element in v:
                item(element)
        elif isinstance(v, dict):
            head(5, len(v))
            for key, element in v.items():
                item(key)
                item(element)
        elif isinstance(v, int) and v >= 0:
            head(0, v)
        elif isinstance(v, int) and v >= -(2 ** 53):
            head(1, -1 - v)
        else:
            out.append(0xfb)
            out.extend(struct.pack('>d', float(v)))

    item(value)
    return bytes(out)


def number_text(value):
    """String(value) for a number, as JavaScript writes it."""
    if math.isnan(value):
        return 'NaN'
    if math.isinf(value):
        return 'Infinity' if value > 0 else '-Infinity'
    if value == int(value) and abs(value) < 1e21:
        return str(int(value))
    text = repr(value)
    if 'e' not in text:
        return text
    mantissa, exponent = text.split('e')
    power = int(exponent)
    if -7 < power < 21:
        return format(decimal.Decimal(text), 'f')
    return f"{mantissa}e{'+' if power > 0 else '-'}{abs(power)}"


def result_text(value):
    """JSON as tinyscript run prints a result: bigints in full."""
    if value is Undefined:
        return None
    if value is None:
        return 'null'
    if value is True:
        return 'true'
    if value is False:
        return 'false'
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        return 'null' if math.isnan(value) or math.isinf(value) else number_text(value)
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=False)
    if isinstance(value, list):
        return '[' + ','.join(result_text(v) or 'null' for v in value) + ']'
    if isinstance(value, dict):
        return '{' + ','.join(json.dumps(str(k), ensure_ascii=False) + ':' + result_text(v)
                              for k, v in value.items() if v is not Undefined) + '}'
    return json.dumps(str(value))


def leb(data, position):
    """An unsigned LEB128 number at position[0], which moves past it."""
    value = 0
    for shift in range(0, 35, 7):
        if position[0] >= len(data):
            raise RuntimeError('truncated unsigned LEB128')
        byte = data[position[0]]
        position[0] += 1
        if shift == 28 and byte & 0xf0:
            raise RuntimeError('unsigned LEB128 overflow')
        value |= (byte & 127) << shift
        if not byte & 128:
            return value
    raise RuntimeError('unsigned LEB128 overflow')


def custom_section(module, name):
    """A WASM or non-executable TSM custom payload, after its name; or None."""
    declarations = module[:8] == b'TSM\0\1\0\0\0'
    if not declarations and module[:8] != b'\0asm\1\0\0\0':
        raise RuntimeError('invalid WebAssembly or tinyscript.metadata header')
    position = [8]
    found = None
    while position[0] < len(module):
        kind = module[position[0]]
        position[0] += 1
        size = leb(module, position)
        end = position[0] + size
        if end > len(module):
            raise RuntimeError('truncated WebAssembly or metadata section')
        if declarations and kind == 10:
            raise RuntimeError('tinyscript.metadata contains executable code')
        if kind == 0:
            section, start = module[position[0]:end], [0]
            length = leb(section, start)
            if length > len(section) - start[0]:
                raise RuntimeError('truncated custom section name')
            if section[start[0]:start[0] + length] == name:
                if found is not None:
                    raise RuntimeError(f'duplicate custom section {name!r}')
                found = section[start[0] + length:]
        position[0] = end
    return found


def host_reply(directory, method, name):
    """A tinyscript:host request's answer, as tinyscript run --host-replies gives it:
    DIR/METHOD/NAME.json, NAME the request's first argument; None when there is no such file."""
    def part(text):
        return isinstance(text, str) and text not in ('', '.', '..') and '/' not in text and '\0' not in text
    if directory is None or not part(method) or not part(name):
        return None
    try:
        with open(os.path.join(directory, method, f'{name}.json'), encoding='utf-8') as reply_file:
            return json.load(reply_file)
    except FileNotFoundError:
        return None


class Host:
    def __init__(self, runtime_path, replies=None):
        self.replies = replies
        self.timers = {}
        self.atomic_waiters = []
        config = wasmtime.Config()
        config.wasm_exceptions = True
        config.wasm_bulk_memory = True
        config.wasm_reference_types = True
        self.engine = wasmtime.Engine(config)
        self.store = wasmtime.Store(self.engine)
        with open(runtime_path, 'rb') as runtime_file:
            self.runtime_bytes = runtime_file.read()
        runtime_module = wasmtime.Module(self.engine, self.runtime_bytes)
        self.runtime_types = {e.name: e.type for e in runtime_module.exports}
        service = wasmtime.Func(self.store, wasmtime.FuncType([wasmtime.ValType.i32()], []), self.service)
        linker = wasmtime.Linker(self.engine)
        linker.define(self.store, 'tinyscript_host', 'service', service)
        callback_type = wasmtime.FuncType([wasmtime.ValType.i32()], [wasmtime.ValType.i32()])
        linker.define(self.store, 'tinyscript_host', 'link', wasmtime.Func(self.store, callback_type, self.link))
        linker.define(self.store, 'tinyscript_host', 'execute', wasmtime.Func(self.store, callback_type, self.execute))
        self.dynamic_instances = {}
        self.dynamic_links = 0
        self.dynamic_calls = 0
        self.runtime = linker.instantiate(self.store, runtime_module).exports(self.store)
        self.memory = self.runtime['memory']
        builtins_bytes = self.read(self.call_runtime('ta_wasm_host_builtins_image'),
                                   self.call_runtime('ta_wasm_host_builtins_length'))
        builtins_module = wasmtime.Module(self.engine, builtins_bytes)
        builtins_linker = wasmtime.Linker(self.engine)
        for item in builtins_module.imports:
            private_name = 'tinyscript.private.' + item.name
            name = private_name if private_name in self.runtime else item.name
            builtins_linker.define(self.store, item.module, item.name, self.runtime[name])
        self.builtins = builtins_linker.instantiate(self.store, builtins_module).exports(self.store)
        table = self.runtime['__indirect_function_table']
        table.set(self.store, self.call_runtime('ta_wasm_host_builtins_globals_slot'), self.builtins['tinyscript.globals'])
        table.set(self.store, self.call_runtime('ta_wasm_host_builtins_resume_slot'), self.builtins['tinyscript.resume'])
        self.bind_continuations(builtins_bytes, self.builtins)

    def bind_continuations(self, module, exports):
        section = custom_section(module, b'tinyscript.continuations')
        if section is None:
            return
        if not section or section[0] != 3:
            raise RuntimeError('incompatible tinyscript.continuations version: expected 3; recompile the program')
        exports['tinyscript.table'].set(self.store, leb(section, [1]), self.runtime['continuation'])

    def call_runtime(self, name, *args):
        return self.runtime[name](self.store, *args)

    def read(self, at, length):
        return bytes(self.memory.read(self.store, at, at + length))

    def link(self, at):
        address, length, identity, globals_address = struct.unpack('<4I', self.read(at, 16))
        if not length:
            self.dynamic_instances.pop(identity, None)
            return 1
        try:
            code = self.read(address, length)
            if custom_section(code, b'tinyscript.bc') is not None:
                raise RuntimeError('dynamic WASM contains bytecode')
            module = wasmtime.Module(self.engine, code)
            linker = wasmtime.Linker(self.engine)
            for item in module.imports:
                linker.define(self.store, item.module, item.name, self.runtime[item.name])
            instance = linker.instantiate(self.store, module)
            exports = instance.exports(self.store)
            exports['tinyscript.globals'](self.store, globals_address)
            self.bind_continuations(code, exports)
            # Catch in WASM, not Python: Wasmtime's Python API does not expose exception values.
            result = next(e.type.results for e in module.exports if e.name == 'main')
            lane = str(result[0]) if result else None
            stored = 'i64.store' if lane == 'i64' else 'f64.store'
            conversion = 'f64.convert_i32_s' if lane == 'i32' else '' if lane else 'f64.const 0'
            adapter = wasmtime.Module(self.engine, f'''(module
                (import "runtime" "memory" (memory 0))
                (import "runtime" "exception" (tag $exception (param i64)))
                (import "program" "main" (func $main {f'(result {lane})' if lane else ''}))
                (func (export "run") (param $window i32) (result i32) (local $thrown i64)
                    (block $caught (result i64)
                        (try_table (catch $exception $caught)
                            local.get $window call $main {conversion} {stored}
                            i32.const 0 return)
                        unreachable)
                    local.set $thrown
                    local.get $window local.get $thrown i64.store i32.const 1))''')
            bridge = wasmtime.Linker(self.engine)
            bridge.define(self.store, 'runtime', 'memory', self.memory)
            bridge.define(self.store, 'runtime', 'exception', self.runtime['exception'])
            bridge.define(self.store, 'program', 'main', exports['main'])
            entry = bridge.instantiate(self.store, adapter).exports(self.store)['run']
            self.dynamic_instances[identity] = (instance, entry)
            self.dynamic_links += 1
            return 1
        except (RuntimeError, wasmtime.WasmtimeError) as error:
            self.dynamic_link_error = error
            return 0

    def execute(self, at):
        identity, slot, window, lane = struct.unpack('<4I', self.read(at, 16))
        instance, entry = self.dynamic_instances[identity]
        self.dynamic_calls += 1
        if slot == 0xfffffffe:
            return instance.exports(self.store)['tinyscript.resume'](self.store, lane, window)
        if slot == 0xffffffff:
            return entry(self.store, window)
        return instance.exports(self.store)['tinyscript.call'](self.store, slot, window)

    def shared_block(self, shared):
        # Resolve each request afresh; waiters retain identities, never memory views.
        identity = int(shared[0])
        address = identity & 0xffffffff
        memory_length = self.memory.data_len(self.store)
        if not address or address % 8 or address + 28 > memory_length:
            raise RuntimeError('invalid shared descriptor')
        data, maximum, length, _, actual_identity, growable = struct.unpack('<4IQI', self.read(address, 28))
        if actual_identity != identity or not data or data % 8 or length > maximum or \
                data + maximum > memory_length or growable > 1:
            raise RuntimeError('invalid shared block')
        return identity, data, length

    def atomics(self, method, args):
        identity, data, length = self.shared_block(args[0])
        index, now = args[1], time.monotonic()
        if method == 'atomics.notify':
            woken = 0
            for waiter in self.atomic_waiters:
                if woken >= args[2]:
                    break
                if waiter['block'] != identity or waiter['index'] != index or \
                        waiter['woken'] or waiter['deadline'] <= now:
                    continue
                waiter['woken'] = True
                waiter['deadline'] = now
                woken += 1
            return woken
        if method not in ('atomics.wait', 'atomics.waitAsync'):
            raise RuntimeError(f'unknown method {method}')
        size, expected, timeout = args[2:5]
        if size not in (4, 8) or not isinstance(index, int) or index < 0 or index % size or index + size > length:
            raise RuntimeError('invalid atomic element')
        value = int.from_bytes(self.read(data + index, size), 'little', signed=True)
        sign = 1 << (size * 8 - 1)
        expected = (int(expected) + sign) % (sign * 2) - sign
        if value != expected:
            return 'not-equal'
        if timeout == 0:
            return 'timed-out'
        deadline = now + timeout / 1000
        if method == 'atomics.wait':
            self.sleep_until(deadline)
            return 'timed-out'
        self.atomic_waiters.append({'block': identity, 'index': index, 'id': args[5],
                                    'deadline': deadline, 'woken': False})
        return 'async'

    def sleep_until(self, deadline):
        if math.isinf(deadline):
            threading.Event().wait()
        while True:
            wait = deadline - time.monotonic()
            if wait <= 0:
                return
            time.sleep(wait)

    def next_reply(self):
        # Deliver one reply, then let the caller drain jobs before selecting another. A timer
        # can notify an infinite waiter; a lone infinite waiter does not keep the host alive.
        identifier = min(self.timers, key=self.timers.get) if self.timers else None
        deadline = self.timers[identifier] if identifier is not None else math.inf
        selected = None
        for index, waiter in enumerate(self.atomic_waiters):
            if math.isfinite(waiter['deadline']) and waiter['deadline'] <= deadline:
                if selected is not None and waiter['deadline'] == deadline:
                    continue
                selected, deadline = index, waiter['deadline']
        if not math.isfinite(deadline):
            return None
        self.sleep_until(deadline)
        if selected is not None:
            waiter = self.atomic_waiters.pop(selected)
            return encode_cbor([2, waiter['id'], 'ok' if waiter['woken'] else 'timed-out'])
        del self.timers[identifier]
        return encode_cbor([2, identifier, Undefined])

    def service(self, at):
        fields = struct.unpack('<5I', self.read(at, 20))
        if not fields[1]:
            reply = self.next_reply()
            if reply is not None:
                if len(reply) > fields[3]:
                    raise RuntimeError('reply too large')
                self.memory.write(self.store, reply, fields[2])
                self.memory.write(self.store, struct.pack('<I', len(reply)), at + 16)
            return
        frame = decode_cbor(self.read(fields[0], fields[1]))
        kind, rest = frame[0], frame[1:]
        identifier, method, args = (0, *rest) if kind == 4 else rest
        if kind == 1 and method == 'timer.set':
            self.timers[identifier] = time.monotonic() + args[0] / 1000
            return
        if kind == 4 and method == 'timer.cancel':
            self.timers.pop(args[0], None)
        if method == 'console.write':
            value = args[0]
            if isinstance(value, bytes):
                value = value.decode()
            elif isinstance(value, float):
                value = number_text(value)
            sys.stdout.write(f'{value}\n')
        if kind == 4:
            return
        if method.startswith('atomics.'):
            reply_value = self.atomics(method, args)
        elif method == 'clock.now':
            reply_value = time.time_ns() // 1000000
        elif method == 'random.next':
            reply_value = random.random()
        else:
            reply_value = host_reply(self.replies, method, args[0] if args else None)
        reply = encode_cbor([2, identifier, reply_value])
        if len(reply) > fields[3]:
            raise RuntimeError('reply too large')
        self.memory.write(self.store, reply, fields[2])
        self.memory.write(self.store, struct.pack('<I', len(reply)), at + 16)

    def open_realm(self, module_bytes):
        at = self.call_runtime('ta_wasm_host_allocate', len(module_bytes))
        self.memory.write(self.store, module_bytes, at)
        status = self.call_runtime('ta_wasm_host_open', at, len(module_bytes))
        if status:
            raise RuntimeError(f'ta_wasm_host_open: {STATUS[status]}')

    def open(self, module_bytes):
        self.open_realm(module_bytes)
        module = wasmtime.Module(self.engine, module_bytes)
        linker = wasmtime.Linker(self.engine)
        for item in module.imports:
            linker.define(self.store, item.module, item.name, self.runtime[item.name])
        self.program = linker.instantiate(self.store, module).exports(self.store)
        self.types = {e.name: e.type for e in module.exports}
        self.bind(module_bytes)

    def open_merged(self):
        """A module tinyscript compile --link wrote: runtime and program in one instance."""
        module_bytes = custom_section(self.runtime_bytes, b'tinyscript.metadata')
        if module_bytes is None:
            raise RuntimeError('not a merged module: no tinyscript.metadata section')
        if module_bytes[:8] != b'TSM\0\1\0\0\0':
            raise RuntimeError('invalid tinyscript.metadata header')
        self.open_realm(module_bytes)
        self.program = self.runtime
        self.types = self.runtime_types
        self.bind(module_bytes)

    def bind(self, module_bytes):
        table = self.runtime['__indirect_function_table']
        table.set(self.store, self.call_runtime('ta_wasm_host_globals_slot'), self.program['tinyscript.globals'])
        if 'tinyscript.call' in self.types:
            table.set(self.store, self.call_runtime('ta_wasm_host_call_slot'), self.program['tinyscript.call'])
        table.set(self.store, self.call_runtime('ta_wasm_host_resume_slot'), self.program['tinyscript.resume'])
        self.bind_continuations(module_bytes, self.program)
        status = self.call_runtime('ta_wasm_host_bind')
        if status:
            raise RuntimeError(f'ta_wasm_host_bind: {STATUS[status]}')
        if 'tinyscript.start' in self.program:
            self.call('tinyscript.start')

    def export_result(self, name):
        """The export's result type as the runtime boxes it (a record's i32 lane is a handle)."""
        encoded = name.encode()
        at = self.call_runtime('ta_wasm_host_allocate', len(encoded))
        self.memory.write(self.store, encoded, at)
        return self.call_runtime('ta_wasm_host_export_result', at, len(encoded))

    def call(self, name):
        self.call_runtime('ta_wasm_host_enter')
        try:
            result = self.program[name](self.store)
            # The drain may collect while Python holds the returned value's bits.
            if result is not None and self.types[name].results[0] == wasmtime.ValType.i64():
                self.call_runtime('ta_wasm_host_keep', result)
            self.call_runtime('ta_wasm_host_drain')
            while True:
                reply = self.next_reply()
                if reply is None:
                    break
                at = self.call_runtime('ta_wasm_host_allocate', len(reply))
                self.memory.write(self.store, reply, at)
                status = self.call_runtime('ta_wasm_host_reply', at, len(reply))
                if status:
                    raise RuntimeError(f'reply: {STATUS[status]}')
                self.call_runtime('ta_wasm_host_drain')
        except wasmtime.Trap as trap:
            if trap.trap_code == wasmtime.TrapCode.STACK_OVERFLOW:
                raise RuntimeError('engine stack overflow') from trap
            status = self.call_runtime('ta_wasm_host_status')
            length = self.call_runtime('ta_wasm_host_reason_length')
            reason = f': {self.read(self.call_runtime("ta_wasm_host_reason"), length).decode()}' if length else ''
            raise RuntimeError(f'{trap.message.splitlines()[0]} [runtime status {STATUS[status] if status < len(STATUS) else status}{reason}]')
        if result is None:
            return Undefined
        bits = result if self.types[name].results[0] == wasmtime.ValType.i64() else \
            self.call_runtime('ta_wasm_host_box', self.export_result(name), float(result))
        settlement = self.call_runtime('ta_wasm_host_settled', bits)
        if settlement == 0:
            raise RuntimeError(f"{name}'s promise is still pending")
        if settlement in (1, 2):
            bits = self.call_runtime('ta_wasm_host_settled_value')
        if settlement == 2:
            if self.call_runtime('ta_wasm_host_describe', bits) == 0:
                text = decode_cbor(self.read(self.call_runtime('ta_wasm_host_result_bytes'),
                                             self.call_runtime('ta_wasm_host_result_length')))
                raise RuntimeError(f'uncaught exception: {text}')
            raise RuntimeError(f"{name}'s promise was rejected")
        status = self.call_runtime('ta_wasm_host_result', bits)
        if status:
            raise RuntimeError(f'result: {STATUS[status]}')
        at, length = self.call_runtime('ta_wasm_host_result_bytes'), self.call_runtime('ta_wasm_host_result_length')
        return decode_cbor(self.read(at, length))


def main():
    arguments = sys.argv[1:]
    replies = None
    expect_timers = arguments[:1] == ['--expect-timers']
    if expect_timers:
        arguments = arguments[1:]
    expect_dynamic = arguments[:1] == ['--expect-dynamic']
    if expect_dynamic:
        arguments = arguments[1:]
    stress = 0
    if arguments[:1] == ['--stress']:
        stress, arguments = int(arguments[1]), arguments[2:]
    if arguments[:1] == ['--host-replies']:
        replies, arguments = arguments[1], arguments[2:]
    runtime_path, module_path = (arguments[:2] + [None])[:2]
    host = Host(runtime_path, replies)
    try:
        if module_path is None:
            host.open_merged()
        else:
            with open(module_path, 'rb') as module:
                host.open(module.read())
        if stress:
            host.call_runtime('ta_wasm_host_stress', stress)
        if 'main' in host.program:
            text = result_text(host.call('main'))
            if text:
                print(text)
        if expect_timers:
            for name, message in (('rejected', 'uncaught exception: Error: payment declined after its deadline'),
                                  ('pending', 'promise is still pending')):
                try:
                    host.call(name)
                except RuntimeError as error:
                    if message not in str(error):
                        raise
                else:
                    raise RuntimeError(f'{name} did not refuse')
                if host.call('receipt') != 'order settled' or host.timers:
                    raise RuntimeError('timer settlement left the host unusable')
            if host.call('quoted') is not None:
                raise RuntimeError('immediate asynchronous reply did not settle')
        if expect_dynamic and (not host.dynamic_links or not host.dynamic_calls):
            raise RuntimeError('dynamic WASM callbacks were not invoked')
    except (RuntimeError, wasmtime.WasmtimeError) as error:
        sys.stdout.flush()
        print(f'tinyscript: {error}', file=sys.stderr)
        sys.exit(1)


main()
