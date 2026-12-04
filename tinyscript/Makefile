CC ?= cc
AR ?= ar
SXML ?= sxml
CFLAGS ?= -O2 -g
WARN := -std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic
CPPFLAGS += -Iinclude -Isrc -Ibuild -I../tinyparse/include
PARSE_SRC := $(filter-out ../tinyparse/src/cli.c,$(wildcard ../tinyparse/src/*.c))
PARSE_OBJ := $(patsubst ../tinyparse/src/%.c,build/parse/%.o,$(PARSE_SRC))
OBJ := $(patsubst src/%.c,build/%.o,$(wildcard src/*.c))
JAVASCRIPT_GRAMMAR := grammar/javascript.scm
TYPESCRIPT_GRAMMAR := grammar/typescript-base.scm
PARSERS := build/javascript-parser.o build/typescript-parser.o

.PHONY: all clean test spec
all: build/tinyscript build/libtinyscript.a
spec: build/reference.md build/instructions.inc build/array-visitors.inc

build/spec.valid: spec/tinyscript.xml spec/mdn-surface.xml spec/tinyscript.xsd spec/validate.xq include/tinyscript.h $(wildcard src/*.[ch] tools/*.c) | build
	$(SXML) validate --schema=spec/tinyscript.xsd $<
	$(SXML) xquery --context-item=$< spec/validate.xq
	touch $@

build/instructions.inc: spec/tinyscript.xml spec/instructions.xsl | build/spec.valid
	$(SXML) transform --force --output=$@ spec/instructions.xsl $<

build/array-visitors.inc: spec/tinyscript.xml spec/array-visitors.xsl | build/spec.valid
	$(SXML) transform --force --output=$@ spec/array-visitors.xsl $<

build/reference.md: spec/tinyscript.xml spec/reference.xsl | build/spec.valid
	$(SXML) transform --force --output=$@ spec/reference.xsl $<

build/unicode.inc: grammar/unicode.xml spec/unicode.xsl | build
	$(SXML) transform --force --output=$@ spec/unicode.xsl $<

build/source.o build/number.o: build/unicode.inc

build/parse/%.o: ../tinyparse/src/%.c | build/parse
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

build/generate-parser: tools/generate-parser.c $(PARSE_OBJ) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

build/javascript-parser.c: $(JAVASCRIPT_GRAMMAR) build/generate-parser
	./build/generate-parser $(JAVASCRIPT_GRAMMAR) > $@.tmp
	mv $@.tmp $@

build/typescript-parser.c: $(JAVASCRIPT_GRAMMAR) $(TYPESCRIPT_GRAMMAR) grammar/typescript.scm build/generate-parser
	./build/generate-parser $(JAVASCRIPT_GRAMMAR) $(TYPESCRIPT_GRAMMAR) grammar/typescript.scm > $@.tmp
	mv $@.tmp $@

build/%-parser.o: build/%-parser.c
	$(CC) -I../tinyparse/src $(CPPFLAGS) $(CFLAGS) -std=c11 -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

build/%.o: src/%.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

build/compiler.o: build/instructions.inc build/array-visitors.inc
build/bigint.o build/wasm.o build/scalar.o build/emit.o build/wire.o build/string.o: build/instructions.inc
build/libtinyscript.a: $(OBJ) $(PARSE_OBJ) $(PARSERS)
	$(AR) rcs $@ $^

build/tinyscript: tools/main.c build/libtinyscript.a | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

build build/parse:
	mkdir -p $@

build/embedding-test: tests/embedding.c build/libtinyscript.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

test: all spec build/embedding-test
	sh tests/cli.sh ./build/tinyscript
	./build/embedding-test

clean:
	rm -rf build

-include $(wildcard build/*.d build/parse/*.d)

QUICKJS := ../tinyactors-core/third_party/quickjs-ng
QUICKJS_OBJ := $(addprefix build/benchmark/,$(addsuffix .o,quickjs dtoa libregexp libunicode))
BENCHMARKS := bench/scalar.js bench/checksum.js bench/calls.js bench/reconnect.js bench/deadline.js bench/collector.js bench/fragments.js bench/deduplicate.js bench/offsets.js bench/recent.js bench/backlog.js bench/policy.js bench/callbacks.js bench/closures.js bench/reduction.js bench/requests.js bench/telemetry.js bench/dispatch.js

.PHONY: bench
bench: build/benchmark/engines
	@set -e; for sample in $(BENCHMARKS); do ./build/benchmark/engines "$$sample"; done

build/benchmark:
	mkdir -p $@

build/benchmark/%.o: $(QUICKJS)/%.c | build/benchmark
	$(CC) $(CFLAGS) -std=c11 -D_GNU_SOURCE -I$(QUICKJS) -c $< -o $@

build/benchmark/engines: bench/engines.c build/libtinyscript.a $(QUICKJS_OBJ)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -I$(QUICKJS) $^ -lm -pthread -o $@

.PHONY: callgrind
callgrind: build/benchmark/engines
	sh bench/callgrind.sh ./build/benchmark/engines build/benchmark/callgrind $(BENCHMARKS)

# Upstream QuickJS is a benchmark peer only. Use its required signed-overflow
# semantics and build in a separate directory from the vendored QuickJS-ng.
UPSTREAM_QUICKJS ?= ../quickjs
UPSTREAM_OBJ := $(addprefix build/benchmark/upstream/,$(addsuffix .o,quickjs dtoa libregexp libunicode cutils))

build/benchmark/upstream:
	mkdir -p $@

build/benchmark/upstream/%.o: $(UPSTREAM_QUICKJS)/%.c $(UPSTREAM_QUICKJS)/VERSION | build/benchmark/upstream
	$(CC) $(CFLAGS) -std=gnu11 -fwrapv -D_GNU_SOURCE -DCONFIG_VERSION='"$(file <$(UPSTREAM_QUICKJS)/VERSION)"' -I$(UPSTREAM_QUICKJS) -MMD -MP -c $< -o $@

build/benchmark/upstream/engines: bench/engines.c build/libtinyscript.a $(UPSTREAM_OBJ)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -DTA_BENCH_PEER='"QuickJS"' -I$(UPSTREAM_QUICKJS) $^ -lm -pthread -o $@

.PHONY: callgrind-upstream
callgrind-upstream: build/benchmark/upstream/engines
	TA_BENCH_PEER=QuickJS sh bench/callgrind.sh $< build/benchmark/upstream/callgrind $(BENCHMARKS)

-include $(wildcard build/benchmark/upstream/*.d)

# Optional host integration. The standalone library and CLI do not link TinyActors.
CORE ?= ../tinyactors-core
CORE_LIB ?= $(CORE)/build/release/lib
W3C_ECMASCRIPT ?= ../tinyactors-test/build/w3c/ecmascript
W3C_CASES := 144 147 148 149 150 151 152 153 155 156 158 159 172 173 174 175 176 179 183 185 \
             186 187 189 190 191 192 193 194 198 199 200 201 205 207 208 210 215 216 220 223 224 225 \
             226 228 229 232 233 234 235 236 237 239 240 241 242 243 244 245 247 252 253 276 \
             277 278 279 280 286 287 294 298 302 303 304 309 310 311 312 318 319 321 322 323 324 325 326 \
             329 330 331 332 333 335 336 337 338 339 342 343 344 346 347 348 349 350 351 352 \
             354 355 364 372 375 376 377 378 387 388 396 399 401 402 403 404 405 406 407 409 \
             411 412 413 416 417 419 421 422 423 436 444 445 446 448 449 451 452 453 456 457 459 460 \
             487 488 495 496 500 501 503 504 505 506 509 510 518 519 520 521 522 525 527 528 529 531 532 533 534 550 551 552 553 \
             554 558 560 562 567 569 570 576 577 578 579 580
build/scxml-test: tests/scxml.c $(CORE)/src/basic_http/basic_http.c build/libtinyscript.a
	$(CC) -Iinclude -I$(CORE)/include -I$(CORE)/tests/support $(CFLAGS) $(WARN) $^ \
	  -L$(CORE_LIB) -ltinyactors_system -ltinyactors_core -ltinyactors_compile -ltinyactors_image -ltinyactors_trace -ltinyactors_base -o $@

.PHONY: scxml-test scxml-survey
scxml-test: build/scxml-test
	./build/scxml-test tests/scxml-environment.scxml tests/scxml-foreach.scxml tests/scxml-payload.scxml tests/scxml-script.scxml
	sh tests/scxml-suite.sh ./build/scxml-test "$(W3C_ECMASCRIPT)" $(W3C_CASES)

scxml-survey: build/scxml-test
	sh tests/scxml-suite.sh ./build/scxml-test "$(W3C_ECMASCRIPT)"
