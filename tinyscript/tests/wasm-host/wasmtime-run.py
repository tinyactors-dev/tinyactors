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
        if v is None:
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
    value, shift = 0, 0
    while True:
        byte = data[position[0]]
        position[0] += 1
        value |= (byte & 127) << shift
        shift += 7
        if not byte & 128:
            return value


def custom_section(module, name):
    """The contents of the module's custom section of that name, after the name; or None."""
    position = [8]
    while position[0] < len(module):
        kind = module[position[0]]
        position[0] += 1
        size = leb(module, position)
        end = position[0] + size
        if kind == 0:
            length = leb(module, position)
            if module[position[0]:position[0] + length] == name:
                return module[position[0] + length:end]
        position[0] = end
    return None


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
        self.runtime = linker.instantiate(self.store, runtime_module).exports(self.store)
        self.memory = self.runtime['memory']

    def call_runtime(self, name, *args):
        return self.runtime[name](self.store, *args)

    def read(self, at, length):
        return bytes(self.memory.read(self.store, at, at + length))

    def service(self, at):
        fields = struct.unpack('<5I', self.read(at, 20))
        frame = decode_cbor(self.read(fields[0], fields[1]))
        kind, rest = frame[0], frame[1:]
        identifier, method, args = (0, *rest) if kind == 4 else rest
        if method == 'console.write':
            value = args[0]
            if isinstance(value, bytes):
                value = value.decode()
            elif isinstance(value, float):
                value = number_text(value)
            sys.stdout.write(f'{value}\n')
        if kind == 4:
            return
        if method == 'clock.now':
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
        module_bytes = custom_section(self.runtime_bytes, b'tinyscript.module')
        if module_bytes is None:
            raise RuntimeError('not a merged module: no tinyscript.module section')
        self.open_realm(module_bytes)
        self.program = self.runtime
        self.types = self.runtime_types
        self.bind(module_bytes)

    def bind(self, module_bytes):
        table = self.runtime['__indirect_function_table']
        table.set(self.store, self.call_runtime('ta_wasm_host_globals_slot'), self.program['tinyscript.globals'])
        if 'tinyscript.call' in self.types:
            table.set(self.store, self.call_runtime('ta_wasm_host_call_slot'), self.program['tinyscript.call'])
        interpreted = custom_section(module_bytes, b'tinyscript.interpreted')
        if interpreted is not None:
            position = [1]
            for _ in range(leb(interpreted, position)):
                width, slot = leb(interpreted, position), leb(interpreted, position)
                self.program['tinyscript.table'].set(self.store, slot, self.runtime[f'run_interpreted/{width}'])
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
            self.call_runtime('ta_wasm_host_drain')
        except wasmtime.Trap as trap:
            status = self.call_runtime('ta_wasm_host_status')
            length = self.call_runtime('ta_wasm_host_reason_length')
            reason = f': {self.read(self.call_runtime("ta_wasm_host_reason"), length).decode()}' if length else ''
            raise RuntimeError(f'{trap.message.splitlines()[0]} [runtime status {STATUS[status] if status < len(STATUS) else status}{reason}]')
        if result is None:
            return Undefined
        bits = result if self.types[name].results[0] == wasmtime.ValType.i64() else \
            self.call_runtime('ta_wasm_host_box', self.export_result(name), float(result))
        status = self.call_runtime('ta_wasm_host_result', bits)
        if status:
            raise RuntimeError(f'result: {STATUS[status]}')
        at, length = self.call_runtime('ta_wasm_host_result_bytes'), self.call_runtime('ta_wasm_host_result_length')
        return decode_cbor(self.read(at, length))


def main():
    arguments = sys.argv[1:]
    replies = None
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
        if 'main' in host.program:
            text = result_text(host.call('main'))
            if text:
                print(text)
    except (RuntimeError, wasmtime.WasmtimeError) as error:
        sys.stdout.flush()
        print(f'tinyscript: {error}', file=sys.stderr)
        sys.exit(1)


main()
