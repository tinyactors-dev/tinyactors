# Every output goes under $(BUILD), so builds of one checkout can run side by side.
BUILD ?= build
CC ?= cc
AR ?= ar
SXML ?= sxml
AST_GREP ?= ast-grep
CFLAGS ?= -O2 -g
WARN := -std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic
CPPFLAGS += -Iinclude -Isrc -I$(BUILD) -I../tinyparse/include
PARSE_SRC := $(filter-out ../tinyparse/src/cli.c,$(wildcard ../tinyparse/src/*.c))
PARSE_OBJ := $(patsubst ../tinyparse/src/%.c,$(BUILD)/parse/%.o,$(PARSE_SRC))
OBJ := $(patsubst src/%.c,$(BUILD)/%.o,$(wildcard src/*.c))
JAVASCRIPT_GRAMMAR := ../tinyparse/grammars/std/javascript/grammar.scm
TYPESCRIPT_GRAMMAR := ../tinyparse/grammars/std/typescript/grammar.scm
# What generate-parser reads for TypeScript: tinyparse's std.javascript and std.typescript, then
# Tinyscript's extension (grammar/typescript.scm says why it is not upstream).
TYPESCRIPT_GRAMMARS := $(JAVASCRIPT_GRAMMAR) $(TYPESCRIPT_GRAMMAR) grammar/typescript.scm
PARSERS := $(BUILD)/javascript-parser.o $(BUILD)/typescript-parser.o

# Headers the sources include, made before any object (-MMD records the rest).
GENERATED := $(BUILD)/instructions.inc $(BUILD)/unicode.inc \
	$(BUILD)/grammar-symbols.h $(BUILD)/grammar-tables.inc $(BUILD)/ir.inc \
	$(BUILD)/ir-rewrite.inc $(BUILD)/estree.inc $(BUILD)/builtins-bc.h
# The grammars' names and node types, from which tools/grammar-symbols.xq writes the symbol and field enums.
GRAMMAR_FACTS := $(BUILD)/javascript-names.txt $(BUILD)/javascript-node-types.json \
	$(BUILD)/typescript-names.txt $(BUILD)/typescript-node-types.json

.PHONY: all clean test spec lint aot-server-test protocol-test protocol-generate api-generate cli-docs test-gates count-w3c count-transcripts FORCE
FORCE:
all: $(BUILD)/tinyscript $(BUILD)/libtinyscript.a $(BUILD)/libtinyscript-runtime.a
spec: $(BUILD)/reference.md $(BUILD)/instructions.inc $(BUILD)/ir.inc $(BUILD)/ir-rewrite.inc $(BUILD)/host-protocol.valid $(BUILD)/host-protocol-vectors.json $(BUILD)/host-protocol-v2.valid $(BUILD)/host-protocol-v2-vectors.json $(BUILD)/host-protocol-fresh $(BUILD)/cli.valid $(BUILD)/cli-docs-fresh $(BUILD)/api-lint $(BUILD)/api-fresh

$(BUILD)/host-protocol.valid: spec/host-protocol.xml spec/host-protocol.xsd spec/xhtml.xsd | $(BUILD)
	$(SXML) validate --schema=spec/host-protocol.xsd $<
	touch $@

$(BUILD)/host-protocol-vectors.json: spec/host-protocol.xml spec/host-protocol-vectors.xq | $(BUILD)/host-protocol.valid
	$(SXML) xquery --method=json --context-item=$< spec/host-protocol-vectors.xq > $@.tmp
	mv $@.tmp $@

$(BUILD)/host-protocol-v2.valid: spec/host-protocol-v2.xml spec/host-protocol.xsd spec/xhtml.xsd | $(BUILD)
	$(SXML) validate --schema=spec/host-protocol.xsd $<
	touch $@

$(BUILD)/host-protocol-v2-vectors.json: spec/host-protocol-v2.xml spec/host-protocol-vectors.xq | $(BUILD)/host-protocol-v2.valid
	$(SXML) xquery --method=json --context-item=$< spec/host-protocol-vectors.xq > $@.tmp
	mv $@.tmp $@

# The host protocol's tables, written from its specification by spec/host-protocol-generate.xq
# and checked in (d-protocol-v2-now): protocol-generate writes them, host-protocol-fresh fails
# when one differs from what the specification gives.
PROTOCOL_GENERATED := engine:src/host-protocol.inc states:protocol/host-protocol-states.inc js:protocol/generated.mjs

protocol-generate: | $(BUILD)/host-protocol-v2.valid
	for pair in $(PROTOCOL_GENERATED); do \
		$(SXML) xquery --context-item=spec/host-protocol-v2.xml --param=target=$${pair%%:*} \
			spec/host-protocol-generate.xq --output=$${pair#*:} --force || exit 1; \
	done

$(BUILD)/host-protocol-fresh: spec/host-protocol-v2.xml spec/host-protocol-generate.xq $(foreach pair,$(PROTOCOL_GENERATED),$(lastword $(subst :, ,$(pair)))) | $(BUILD)/host-protocol-v2.valid
	for pair in $(PROTOCOL_GENERATED); do \
		$(SXML) xquery --context-item=spec/host-protocol-v2.xml --param=target=$${pair%%:*} \
			spec/host-protocol-generate.xq --output=$@.tmp --force || exit 1; \
		cmp -s $@.tmp $${pair#*:} || { echo "$${pair#*:} is stale: run mise run protocol-generate"; exit 1; }; \
	done
	touch $@

# The embedding API's contract (spec/api.xml): valid; the same as the headers as clang reads them
# (tools/api-describe.rb) and as the protocol's state table (spec/api-lint.xq); its binding tables,
# written by spec/api-generate.xq and checked in, fresh (api-generate writes them); and its
# scenarios as C tables for the embedding suite's api group.
API_GENERATED := json:api/api.json js:api/api.mjs

$(BUILD)/api.valid: spec/api.xml spec/api.xsd spec/xhtml.xsd | $(BUILD)
	$(SXML) validate --schema=spec/api.xsd $<
	touch $@

$(BUILD)/tinyscript.api.json: include/tinyscript.h tools/api-describe.rb | $(BUILD)
	ruby tools/api-describe.rb include/tinyscript.h ta_tinyscript_ > $@.tmp
	mv $@.tmp $@

$(BUILD)/datamodel.api.json: datamodel/datamodel.h tools/api-describe.rb | $(BUILD)
	ruby tools/api-describe.rb datamodel/datamodel.h ta_tinyscript_datamodel_ include $(CORE)/include > $@.tmp
	mv $@.tmp $@

$(BUILD)/api-lint: spec/api.xml spec/api-lint.xq spec/host-protocol-v2.xml $(BUILD)/tinyscript.api.json $(BUILD)/datamodel.api.json | $(BUILD)/api.valid
	$(SXML) xquery --context-item=spec/api.xml --param=described='$(BUILD)/tinyscript.api.json $(BUILD)/datamodel.api.json' spec/api-lint.xq
	touch $@

api-generate: | $(BUILD)/api.valid
	for pair in $(API_GENERATED); do \
		$(SXML) xquery --context-item=spec/api.xml --param=target=$${pair%%:*} spec/api-generate.xq --output=$${pair#*:} --force || exit 1; \
	done

$(BUILD)/api-fresh: spec/api.xml spec/api-generate.xq spec/host-protocol-v2.xml $(foreach pair,$(API_GENERATED),$(lastword $(subst :, ,$(pair)))) | $(BUILD)/api.valid
	for pair in $(API_GENERATED); do \
		$(SXML) xquery --context-item=spec/api.xml --param=target=$${pair%%:*} spec/api-generate.xq --output=$@.tmp --force || exit 1; \
		cmp -s $@.tmp $${pair#*:} || { echo "$${pair#*:} is stale: run mise run api-generate"; exit 1; }; \
	done
	touch $@

$(BUILD)/api-scenarios.inc: spec/api.xml spec/api-generate.xq | $(BUILD)/api.valid
	$(SXML) xquery --context-item=spec/api.xml --param=target=c spec/api-generate.xq --output=$@ --force

$(BUILD)/spec.valid: spec/tinyscript.xml spec/tiers.xml spec/mdn-surface.xml spec/tinyscript.xsd spec/validate.xq README.md include/tinyscript.h $(wildcard src/*.[ch] tools/*.c apps/cli/*.[ch] datamodel/*.[ch]) | $(BUILD)
	$(SXML) validate --schema=spec/tinyscript.xsd $<
	$(SXML) xquery --context-item=$< spec/validate.xq
	touch $@

$(BUILD)/instructions.inc: spec/tinyscript.xml spec/instructions.xsl | $(BUILD)/spec.valid
	$(SXML) transform --force --output=$@ spec/instructions.xsl $<

$(BUILD)/ir.inc: spec/tinyscript.xml spec/ir.xsl | $(BUILD)/spec.valid
	$(SXML) transform --force --output=$@ spec/ir.xsl $<

$(BUILD)/ir-rewrite.inc: spec/tinyscript.xml spec/ir-rewrite.xsl | $(BUILD)/spec.valid
	$(SXML) transform --force --output=$@ spec/ir-rewrite.xsl $<

$(BUILD)/reference.md: spec/tinyscript.xml spec/reference.xsl spec/api.xml | $(BUILD)/spec.valid
	$(SXML) transform --force --output=$@ spec/reference.xsl $<

$(BUILD)/unicode.inc: grammar/unicode.xml spec/unicode.xsl | $(BUILD)
	$(SXML) transform --force --output=$@ spec/unicode.xsl $<

$(BUILD)/parse/%.o: ../tinyparse/src/%.c | $(BUILD)/parse
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

$(BUILD)/generate-parser: tools/generate-parser.c $(PARSE_OBJ) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/javascript-parser.c: $(JAVASCRIPT_GRAMMAR) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser $(JAVASCRIPT_GRAMMAR) > $@.tmp
	mv $@.tmp $@

$(BUILD)/typescript-parser.c: $(TYPESCRIPT_GRAMMARS) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser $(TYPESCRIPT_GRAMMARS) > $@.tmp
	mv $@.tmp $@

$(BUILD)/typescript-grammar.c: $(TYPESCRIPT_GRAMMARS) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser --schemes $(TYPESCRIPT_GRAMMARS) > $@.tmp
	mv $@.tmp $@

$(BUILD)/javascript-names.txt: $(JAVASCRIPT_GRAMMAR) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser --names $(JAVASCRIPT_GRAMMAR) > $@.tmp
	mv $@.tmp $@

$(BUILD)/javascript-node-types.json: $(JAVASCRIPT_GRAMMAR) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser --node-types $(JAVASCRIPT_GRAMMAR) > $@.tmp
	mv $@.tmp $@

$(BUILD)/typescript-names.txt: $(TYPESCRIPT_GRAMMARS) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser --names $(TYPESCRIPT_GRAMMARS) > $@.tmp
	mv $@.tmp $@

$(BUILD)/typescript-node-types.json: $(TYPESCRIPT_GRAMMARS) $(BUILD)/generate-parser
	./$(BUILD)/generate-parser --node-types $(TYPESCRIPT_GRAMMARS) > $@.tmp
	mv $@.tmp $@

GRAMMAR_SYMBOLS_QUERY = $(SXML) xquery --param=javascript-names=$(BUILD)/javascript-names.txt \
	--param=javascript-types=$(BUILD)/javascript-node-types.json --param=typescript-names=$(BUILD)/typescript-names.txt \
	--param=typescript-types=$(BUILD)/typescript-node-types.json tools/grammar-symbols.xq

$(BUILD)/grammar-symbols.h: tools/grammar-symbols.xq $(GRAMMAR_FACTS)
	$(GRAMMAR_SYMBOLS_QUERY) --param=part=header > $@.tmp
	mv $@.tmp $@

# The ESTree projection's tables, checked against the grammars' symbols and fields.
$(BUILD)/estree.inc: spec/tinyscript.xml spec/estree.xq $(BUILD)/grammar-symbols.h | $(BUILD)/spec.valid
	$(SXML) xquery --context-item=spec/tinyscript.xml --param=symbols=$(BUILD)/grammar-symbols.h spec/estree.xq > $@.tmp
	mv $@.tmp $@

$(BUILD)/grammar-tables.inc: tools/grammar-symbols.xq $(GRAMMAR_FACTS)
	$(GRAMMAR_SYMBOLS_QUERY) --param=part=tables > $@.tmp
	mv $@.tmp $@

$(BUILD)/%-parser.o: $(BUILD)/%-parser.c
	$(CC) -I../tinyparse/src $(CPPFLAGS) $(CFLAGS) -std=c11 -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

$(BUILD)/%.o: src/%.c | $(BUILD) $(GENERATED)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

# The built-ins' bytecode (d-bc-builtins): builtins-bc.h names each function a builtins/NAME.ts
# exports, before any object; compile-builtins, the library's other objects with tools/builtins-stub.c
# in place of src/builtins-bc.c, compiles them all and writes the module builtins-bc.c includes.
BUILTINS_SRC := $(sort $(wildcard builtins/*.ts))
BUILTINS_QUERY = $(SXML) xquery --allow-file-access --method=text --param=directory=builtins tools/builtins-bc.xq

$(BUILD)/builtins-bc.h: tools/builtins-bc.xq $(BUILTINS_SRC) | $(BUILD)
	$(BUILTINS_QUERY) --param=part=header > $@.tmp
	mv $@.tmp $@

$(BUILD)/builtins-names.txt: tools/builtins-bc.xq $(BUILTINS_SRC) | $(BUILD)
	$(BUILTINS_QUERY) --param=part=names > $@.tmp
	mv $@.tmp $@

$(BUILD)/compile-builtins: tools/compile-builtins.c tools/builtins-stub.c $(filter-out $(BUILD)/builtins-bc.o,$(OBJ)) $(PARSE_OBJ) $(PARSERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/builtins-bc.inc: $(BUILD)/compile-builtins $(BUILD)/builtins-names.txt $(BUILTINS_SRC)
	./$(BUILD)/compile-builtins builtins $(BUILD)/builtins-names.txt $@

$(BUILD)/builtins-bc.o: $(BUILD)/builtins-bc.inc

$(BUILD)/libtinyscript.a: $(OBJ) $(PARSE_OBJ) $(PARSERS)
	rm -f $@ && $(AR) rcs $@ $^

# The library without the compiler, for hosts that run code built ahead of time (docs/compiler.md,
# "Running ahead-of-time code without the compiler"): the objects below and the parsers stay out, and
# tools/wasm-runtime/no-compiler.c refuses eval, new Function and evaluateScript (UNSUPPORTED), as
# in tinyscript-runtime-core.wasm. It needs nothing from the C library but memcpy and memset.
COMPILE_NAMES := binding code commonjs compiler discovery emit emit-bc estree hints imports ir ir-opt \
	literal place protocol resolve shadow source $(patsubst src/%.c,%,$(wildcard src/lower-tree*.c))
RUNTIME_OBJ := $(filter-out $(COMPILE_NAMES:%=$(BUILD)/%.o),$(OBJ)) $(BUILD)/no-compiler.o

$(BUILD)/no-compiler.o: tools/wasm-runtime/no-compiler.c | $(BUILD) $(GENERATED)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

$(BUILD)/libtinyscript-runtime.a: $(RUNTIME_OBJ)
	rm -f $@ && $(AR) rcs $@ $^

# examples/aot-server, linked as its comment says (the archive and no flag), runs a build of
# order-total.ts; the archive holds no compiler.
$(BUILD)/aot-server: examples/aot-server/server.c $(BUILD)/libtinyscript-runtime.a
	$(CC) -Iinclude $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/order-total.tsb: examples/aot-server/order-total.ts $(BUILD)/tinyscript
	./$(BUILD)/tinyscript build -o $@ $<

aot-server-test: $(BUILD)/aot-server $(BUILD)/order-total.tsb
	! $(AR) t $(BUILD)/libtinyscript-runtime.a | grep -qx compiler.o
	test "$$(printf '3 1999 10\n1 250 0\n' | ./$(BUILD)/aot-server $(BUILD)/order-total.tsb | tr '\n' ' ')" = '5397 250 '

# The tool is the application in apps/cli (apps/AGENTS.md). It alone uses threads (test262's agents,
# apps/cli/agents.c); the library calls none. Its platform files are the ones PLATFORMS names
# (apps/cli/platform_linux.c, as mise/lib/platform_files.rb chooses them; the mise tasks pass the
# host's, and make alone names the OS uname does), and its runtimes, for build --target wasm, are
# apps/cli/runtimes-$(RUNTIMES).c: none, or embedded, which needs the two runtimes built (mise run
# wasm-host:build passes it).
PLATFORMS ?= $(subst darwin,macos,$(shell uname -s | tr A-Z a-z)) hosted
RUNTIMES ?= none
CLI := apps/cli
TOOL_SRC := $(CLI)/main.c $(CLI)/agents.c $(CLI)/shell.c $(foreach platform,$(PLATFORMS),$(wildcard $(CLI)/*_$(platform).c))
TOOL_RUNTIMES_none :=
TOOL_RUNTIMES_embedded := $(BUILD)/tinyscript-runtime.wasm $(BUILD)/tinyscript-runtime-core.wasm

$(BUILD)/runtimes.o: $(CLI)/runtimes-$(RUNTIMES).c $(CLI)/runtimes.h $(TOOL_RUNTIMES_$(RUNTIMES)) $(BUILD)/runtimes.choice | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -std=c23 --embed-dir=$(BUILD) -c $< -o $@

# Which runtimes file the last build linked: a change of RUNTIMES compiles runtimes.o again.
$(BUILD)/runtimes.choice: FORCE | $(BUILD)
	@echo $(RUNTIMES) | cmp -s - $@ || echo $(RUNTIMES) > $@

$(BUILD)/tinyscript: $(TOOL_SRC) $(CLI)/agents.h $(CLI)/platform.h $(CLI)/shell.h $(BUILD)/runtimes.o $(BUILD)/libtinyscript.a $(BUILD)/cli.inc $(BUILD)/cli-app.inc | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -pthread $(filter-out %.inc %.h,$^) -o $@

# The tool's TypeScript layer (apps/AGENTS.md): compile-app compiles apps/cli/cli.ts with the library
# into a bytecode image, written as the byte array apps/cli/shell.c opens.
$(BUILD)/compile-app: tools/compile-app.c $(BUILD)/libtinyscript.a | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/cli-app.inc: $(BUILD)/compile-app $(CLI)/cli.ts
	./$(BUILD)/compile-app $(CLI)/cli.ts cli_app_image $@.tmp
	mv $@.tmp $@

# The tool's command line (spec/cli.xml): its option and command tables and help texts, and the
# inventory of callers still using the commands and flags it hides (spec/cli-callers.xml).
$(BUILD)/cli.valid: spec/cli.xml spec/cli-callers.xml spec/cli.xsd | $(BUILD)
	$(SXML) validate --schema=spec/cli.xsd spec/cli.xml spec/cli-callers.xml
	touch $@

# The tool's reference, docs/cli.md, written from spec/cli.xml and checked in: cli-docs writes it,
# cli-docs-fresh fails make spec when it is stale.
cli-docs: | $(BUILD)/cli.valid
	$(SXML) transform --force --output=docs/cli.md spec/cli-docs.xsl spec/cli.xml

$(BUILD)/cli-docs-fresh: spec/cli.xml spec/cli-docs.xsl docs/cli.md | $(BUILD)/cli.valid
	$(SXML) transform --force --output=$@.tmp spec/cli-docs.xsl spec/cli.xml
	cmp -s $@.tmp docs/cli.md || { echo "docs/cli.md is stale: run mise run cli-docs"; exit 1; }
	touch $@

# --version prints TINYSCRIPT_VERSION when a release build sets it, else the specification's version with -dev.
TINYSCRIPT_VERSION ?=
$(BUILD)/cli.inc: spec/cli.xml spec/cli.xsl spec/tinyscript.xml | $(BUILD)/cli.valid
	$(SXML) transform --force --param=version='$(TINYSCRIPT_VERSION)' --output=$@ spec/cli.xsl $<

$(BUILD) $(BUILD)/parse:
	mkdir -p $@

# The embedding suite: support.c runs the groups suite.xml lists; each group is a C file with an XML
# file of the same name listing its tests, from which generate.xsl writes the table the C file includes.
EMBEDDING_GROUPS := $(patsubst tests/embedding/%.xml,%,$(filter-out tests/embedding/suite.xml,$(wildcard tests/embedding/*.xml)))
EMBEDDING_OBJ := $(BUILD)/embedding/support.o $(EMBEDDING_GROUPS:%=$(BUILD)/embedding/%.o)
.SECONDARY: $(EMBEDDING_GROUPS:%=$(BUILD)/embedding/%.inc) $(EMBEDDING_GROUPS:%=$(BUILD)/embedding/%.valid) $(BUILD)/embedding/suite.valid

$(BUILD)/embedding:
	mkdir -p $@

$(BUILD)/embedding/%.valid: tests/embedding/%.xml tests/embedding/embedding.xsd | $(BUILD)/embedding
	$(SXML) validate --schema=tests/embedding/embedding.xsd $< && touch $@

$(BUILD)/embedding/%.inc: tests/embedding/%.xml tests/embedding/generate.xsl $(BUILD)/embedding/%.valid
	$(SXML) transform --force --output=$@ tests/embedding/generate.xsl $<

$(BUILD)/embedding-suite.inc: tests/embedding/suite.xml tests/embedding/generate.xsl $(BUILD)/embedding/suite.valid $(EMBEDDING_GROUPS:%=tests/embedding/%.xml)
	$(SXML) transform --force --param=groups='$(EMBEDDING_GROUPS)' --output=$@ tests/embedding/generate.xsl $<

$(BUILD)/embedding/support.o: tests/embedding/support.c $(BUILD)/embedding-suite.inc | $(GENERATED)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/embedding/%.o: tests/embedding/%.c $(BUILD)/embedding/%.inc | $(GENERATED)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/embedding/api.o: $(BUILD)/api-scenarios.inc

# heap/shared_threads runs two executors on two threads (the test, not the library, starts them).
$(BUILD)/embedding-test: $(EMBEDDING_OBJ) $(BUILD)/libtinyscript.a
	$(CC) $(CFLAGS) -pthread $^ -o $@

$(BUILD)/intl-host-test: tests/intl-host.c $(BUILD)/libtinyscript.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/regexp-engine-test: tests/regexp-engine.c $(BUILD)/libtinyscript.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/ir-test: tests/ir.c $(BUILD)/libtinyscript.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/estree-test: tests/estree.c $(BUILD)/libtinyscript.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD)/protocol-engine-adapter: protocol/engine-adapter.c protocol/host-protocol-states.inc $(BUILD)/libtinyscript.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter-out %.inc,$^) -o $@

# The three-parameter rule over src/, datamodel/, tests/, bench/ and tools/: the rules'
# tests, then a scan that fails on any function or callback with four or more parameters.
lint:
	$(AST_GREP) test --skip-snapshot-tests
	$(AST_GREP) scan

protocol-test: $(BUILD)/host-protocol-v2-vectors.json $(BUILD)/protocol-engine-adapter
	node protocol/harness.mjs --side=host --vectors=$(BUILD)/host-protocol-v2-vectors.json -- node protocol/host-adapter.mjs
	node protocol/harness.mjs --side=engine --vectors=$(BUILD)/host-protocol-v2-vectors.json -- ./$(BUILD)/protocol-engine-adapter

test: lint all spec aot-server-test $(BUILD)/embedding-test $(BUILD)/intl-host-test $(BUILD)/regexp-engine-test $(BUILD)/ir-test $(BUILD)/estree-test protocol-test
	SXML=$(SXML) ruby mise/tasks/cases --binary ./$(BUILD)/tinyscript
	./$(BUILD)/embedding-test
	./$(BUILD)/intl-host-test
	./$(BUILD)/regexp-engine-test tests/regexp-vectors.txt
	./$(BUILD)/ir-test
	sh tests/ir-spec.sh $(SXML)
	sh tests/operator-spec.sh $(SXML)

# The ratchet (mise/lib/tinyscript/checks.rb): land requires test-gates to pass,
# and counts the counted suites, whose counts may not get worse (tests/counts.txt).
test-gates: lint all spec aot-server-test $(BUILD)/embedding-test $(BUILD)/regexp-engine-test $(BUILD)/ir-test $(BUILD)/estree-test $(BUILD)/scxml-test $(BUILD)/datamodel-test
	./$(BUILD)/regexp-engine-test tests/regexp-vectors.txt
	./$(BUILD)/ir-test
	sh tests/ir-spec.sh $(SXML)
	sh tests/operator-spec.sh $(SXML)

count-w3c: $(BUILD)/scxml-test
	-sh tests/scxml-suite.sh ./$(BUILD)/scxml-test "$(W3C_ECMASCRIPT)" $(W3C_CASES)

count-transcripts: $(BUILD)/replay $(BUILD)/replay-quickjs
	-SXML=$(SXML) OUT=$(BUILD)/transcripts sh tests/transcripts/run.sh ./$(BUILD)/replay ./$(BUILD)/replay-quickjs

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/*.d $(BUILD)/parse/*.d $(BUILD)/embedding/*.d)

QUICKJS := ../tinyactors-core/third_party/quickjs-ng
QUICKJS_OBJ := $(addprefix $(BUILD)/benchmark/,$(addsuffix .o,quickjs dtoa libregexp libunicode))
BENCHMARKS := bench/scalar.js bench/checksum.js bench/calls.js bench/reconnect.js bench/deadline.js bench/collector.js bench/fragments.js bench/deduplicate.js bench/offsets.js bench/recent.js bench/backlog.js bench/policy.js bench/callbacks.js bench/closures.js bench/reduction.js bench/requests.js bench/telemetry.js bench/dispatch.js

.PHONY: bench
bench: $(BUILD)/benchmark/engines
	@set -e; for sample in $(BENCHMARKS); do ./$(BUILD)/benchmark/engines "$$sample"; done

$(BUILD)/benchmark:
	mkdir -p $@

$(BUILD)/benchmark/%.o: $(QUICKJS)/%.c | $(BUILD)/benchmark
	$(CC) $(CFLAGS) -std=c11 -D_GNU_SOURCE -I$(QUICKJS) -c $< -o $@

$(BUILD)/benchmark/engines: bench/engines.c $(BUILD)/libtinyscript.a $(QUICKJS_OBJ)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -I$(QUICKJS) $^ -lm -pthread -o $@

$(BUILD)/benchmark/profiles: bench/profiles.c $(BUILD)/libtinyscript.a $(QUICKJS_OBJ)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -I$(QUICKJS) $^ -lm -pthread -o $@

.PHONY: transcripts
$(BUILD)/replay: tests/replay.c tests/transcripts/replay-data.c tests/transcripts/replay-data.h $(BUILD)/libtinyscript.a
	$(CC) $(CPPFLAGS) -Itests $(CFLAGS) $(WARN) tests/replay.c tests/transcripts/replay-data.c $(BUILD)/libtinyscript.a -lm -o $@

$(BUILD)/replay-quickjs: tests/replay-quickjs.c tests/transcripts/replay-data.c tests/transcripts/replay-data.h tests/transcripts/timers-quickjs.h tests/transcripts/encoding-quickjs.h $(QUICKJS_OBJ)
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -I$(QUICKJS) -Itests tests/replay-quickjs.c tests/transcripts/replay-data.c $(QUICKJS_OBJ) -lm -pthread -o $@

transcripts: $(BUILD)/replay $(BUILD)/replay-quickjs
	SXML=$(SXML) OUT=$(BUILD)/transcripts sh tests/transcripts/run.sh ./$(BUILD)/replay ./$(BUILD)/replay-quickjs

.PHONY: callgrind
callgrind: $(BUILD)/benchmark/engines
	sh bench/callgrind.sh ./$(BUILD)/benchmark/engines $(BUILD)/benchmark/callgrind $(BENCHMARKS)

# Upstream QuickJS is a benchmark peer only. Use its required signed-overflow
# semantics and build in a separate directory from the vendored QuickJS-ng.
UPSTREAM_QUICKJS ?= ../quickjs
UPSTREAM_OBJ := $(addprefix $(BUILD)/benchmark/upstream/,$(addsuffix .o,quickjs dtoa libregexp libunicode cutils))

$(BUILD)/benchmark/upstream:
	mkdir -p $@

$(BUILD)/benchmark/upstream/%.o: $(UPSTREAM_QUICKJS)/%.c $(UPSTREAM_QUICKJS)/VERSION | $(BUILD)/benchmark/upstream
	$(CC) $(CFLAGS) -std=gnu11 -fwrapv -D_GNU_SOURCE -DCONFIG_VERSION='"$(file <$(UPSTREAM_QUICKJS)/VERSION)"' -I$(UPSTREAM_QUICKJS) -MMD -MP -c $< -o $@

$(BUILD)/benchmark/upstream/engines: bench/engines.c $(BUILD)/libtinyscript.a $(UPSTREAM_OBJ)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -DTA_BENCH_PEER='"QuickJS"' -I$(UPSTREAM_QUICKJS) $^ -lm -pthread -o $@

.PHONY: callgrind-upstream
callgrind-upstream: $(BUILD)/benchmark/upstream/engines
	TA_BENCH_PEER=QuickJS sh bench/callgrind.sh $< $(BUILD)/benchmark/upstream/callgrind $(BENCHMARKS)

-include $(wildcard $(BUILD)/benchmark/upstream/*.d)

# Optional host integration. The standalone library and CLI do not link TinyActors.
CORE ?= ../tinyactors-core
CORE_LIB ?= $(CORE)/build/release/lib
W3C_ECMASCRIPT ?= ../tinyactors-test/build/w3c/ecmascript
# With no explicit cases, read the complete official manifest.
W3C_CASES ?=
# The SCXML datamodel (datamodel/datamodel.h, d-datamodel-library): a library of its own over
# include/tinyscript.h and core's public headers, freestanding as src/ is. XML content is parsed with
# tinyxml's txml, compiled in.
TXML ?= ../tinyxml/include
DATAMODEL_CPPFLAGS := -Iinclude -Idatamodel -I$(BUILD) -I$(CORE)/include -I$(TXML)
$(BUILD)/datamodel-dom.inc: datamodel/dom.ts | $(BUILD)
	LC_ALL=C od -An -v -tu1 $< | awk '{for (i=1;i<=NF;i++) printf "%s,", $$i; print ""}' > $@

$(BUILD)/datamodel/datamodel.o: datamodel/datamodel.c datamodel/datamodel.h include/tinyscript.h $(BUILD)/datamodel-dom.inc | $(BUILD)
	@mkdir -p $(BUILD)/datamodel
	$(CC) $(DATAMODEL_CPPFLAGS) $(CFLAGS) $(WARN) -ffreestanding -fno-builtin -MMD -MP -c $< -o $@

$(BUILD)/datamodel/txml.o: $(TXML)/txml.c $(TXML)/txml.h | $(BUILD)
	@mkdir -p $(BUILD)/datamodel
	$(CC) -I$(TXML) $(CFLAGS) -std=c11 -w -c $< -o $@

$(BUILD)/libtinyscript-datamodel.a: $(BUILD)/datamodel/datamodel.o $(BUILD)/datamodel/txml.o
	rm -f $@
	rm -f $@ && $(AR) rcs $@ $^

CORE_LINK := -L$(CORE_LIB) -ltinyactors_system -ltinyactors_core -ltinyactors_compile -ltinyactors_image -ltinyactors_trace -ltinyactors_base

# The library's own tests, through core's system (test.c may use the C library).
$(BUILD)/datamodel-test: datamodel/test.c $(BUILD)/libtinyscript-datamodel.a $(BUILD)/libtinyscript.a
	$(CC) $(DATAMODEL_CPPFLAGS) $(CFLAGS) $(WARN) $(filter %.c %.a,$^) $(CORE_LINK) -o $@

SCXML_DATAMODEL := $(BUILD)/libtinyscript-datamodel.a $(BUILD)/libtinyscript.a
$(BUILD)/scxml-test: tests/scxml.c $(CORE)/src/basic_http/basic_http.c $(SCXML_DATAMODEL)
	$(CC) -Iinclude -Idatamodel -Itests -I$(CORE)/include -I$(CORE)/src -I$(CORE)/tests/support $(CFLAGS) $(WARN) $(filter %.c %.a,$^) \
	  $(CORE_LINK) -o $@

# The conformance driver (../tinyactors-test/docs/driver.md): core's ta-conform, compiled from core's
# tree, with tests/scxml-conform.c in place of its datamodel.c, offering the adapter as "tinyscript".
CONFORM := $(addprefix $(CORE)/tools/conform/,conform.c vectors.c scenario.c w3c.c)
$(BUILD)/conform/%.o: $(CORE)/tools/conform/%.c | $(BUILD)
	@mkdir -p $(BUILD)/conform
	$(CC) -I$(CORE)/include -I$(CORE)/tests $(CFLAGS) -std=c11 -c $< -o $@

$(BUILD)/scxml-conform: tests/scxml-conform.c $(patsubst $(CORE)/tools/conform/%.c,$(BUILD)/conform/%.o,$(CONFORM)) $(SCXML_DATAMODEL)
	$(CC) -Iinclude -Idatamodel -Itests -I$(CORE)/include -I$(CORE)/src -I$(CORE)/tests -I$(CORE)/tools/conform $(CFLAGS) $(WARN) $(filter %.c %.o %.a,$^) \
	  -L$(CORE_LIB) -ltinyactors_host -ltinyactors_runtime -ltinyactors_datamodel_ecmascript -ltinyactors_quickjs -ltinyactors_basic_http \
	  -ltinyactors_system -ltinyactors_core -ltinyactors_compile -ltinyactors_image -ltinyactors_trace -ltinyactors_otlp -ltinyactors_base -lm -pthread -o $@

.PHONY: scxml-test scxml-survey scxml-conform
scxml-test: $(BUILD)/scxml-test $(BUILD)/datamodel-test
	./$(BUILD)/datamodel-test
	./$(BUILD)/scxml-test tests/scxml-environment.scxml tests/scxml-foreach.scxml tests/scxml-payload.scxml tests/scxml-script.scxml tests/scxml-session-var.scxml tests/scxml-dom.scxml
	sh tests/scxml-suite.sh ./$(BUILD)/scxml-test "$(W3C_ECMASCRIPT)" $(W3C_CASES)

# The scenarios a session's storage must pass (p1-state): hibernation, migration and snapshots.
SCXML_SCENARIOS ?= hibernate migrate snapshot
scxml-conform: $(BUILD)/scxml-conform
	sh tests/scxml-conform.sh ./$(BUILD)/scxml-conform $(SCXML_SCENARIOS)

scxml-survey: $(BUILD)/scxml-test
	sh tests/scxml-suite.sh ./$(BUILD)/scxml-test "$(W3C_ECMASCRIPT)"

# tinyscript-runtime.wasm (docs/wasm-host.md): the library compiled for wasm32 with the glue that
# exports its intrinsics to a --target wasm module, built by mise run wasm-host:build, which
# passes WASM_CC (the pinned zig cc for wasm32-freestanding) and WASM_AS (the pinned clang for wasm32).
# TypeScript parses on tinyparse's VM from the packed grammar (tools/wasm-runtime/typescript-vm.c says why).
WASM_CC ?= false
WASM_AS ?= false
WASM := $(BUILD)/wasm32
WASM_FLAGS := -O2 -std=c11 -ffreestanding -fno-builtin -mbulk-memory -fvisibility=hidden
WASM_OBJ := $(patsubst src/%.c,$(WASM)/%.o,$(wildcard src/*.c)) \
	$(patsubst ../tinyparse/src/%.c,$(WASM)/parse/%.o,$(PARSE_SRC)) \
	$(WASM)/javascript-parser.o $(WASM)/typescript-grammar.o $(WASM)/typescript-vm.o $(WASM)/runtime.o $(WASM)/throw.o

$(WASM)/%.o: src/%.c | $(WASM) $(GENERATED)
	$(WASM_CC) $(CPPFLAGS) $(WASM_FLAGS) -MMD -MP -c $< -o $@

$(WASM)/builtins-bc.o: $(BUILD)/builtins-bc.inc

$(WASM)/parse/%.o: ../tinyparse/src/%.c | $(WASM)/parse
	$(WASM_CC) $(CPPFLAGS) $(WASM_FLAGS) -MMD -MP -c $< -o $@

$(WASM)/javascript-parser.o: $(BUILD)/javascript-parser.c | $(WASM)
	$(WASM_CC) -I../tinyparse/src -isystem tools/wasm-runtime/include $(CPPFLAGS) $(WASM_FLAGS) -c $< -o $@

$(WASM)/typescript-grammar.o: $(BUILD)/typescript-grammar.c | $(WASM)
	$(WASM_CC) $(CPPFLAGS) $(WASM_FLAGS) -c $< -o $@

$(WASM)/typescript-vm.o: tools/wasm-runtime/typescript-vm.c | $(WASM)
	$(WASM_CC) $(CPPFLAGS) $(WASM_FLAGS) $(WARN) -c $< -o $@

$(WASM)/generate: tools/wasm-runtime/generate.c | $(WASM) $(GENERATED)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< -o $@

$(WASM)/wasm-runtime-exports.inc: $(WASM)/generate
	./$(WASM)/generate > $@.tmp
	mv $@.tmp $@

$(WASM)/runtime.o: tools/wasm-runtime/runtime.c $(WASM)/wasm-runtime-exports.inc | $(GENERATED)
	$(WASM_CC) -I$(WASM) $(CPPFLAGS) $(WASM_FLAGS) $(WARN) -MMD -MP -c $< -o $@

$(WASM)/throw.o: tools/wasm-runtime/throw.s | $(WASM)
	$(WASM_AS) -mexception-handling -c $< -o $@

WASM_LINK := -Wl,--no-entry -Wl,--export-table -Wl,--export=exception -Wl,--gc-sections -Wl,--strip-debug \
	-Wl,-z,stack-size=1048576

$(BUILD)/tinyscript-runtime.wasm: $(WASM_OBJ)
	$(WASM_CC) $(WASM_LINK) $^ -o $@

# The runtime without the compile at run time (tools/wasm-runtime/no-compiler.c): half the size.
$(BUILD)/tinyscript-runtime-core.wasm: $(filter-out $(WASM)/compiler.o,$(WASM_OBJ)) $(WASM)/no-compiler.o
	$(WASM_CC) $(WASM_LINK) $^ -o $@

$(WASM)/no-compiler.o: tools/wasm-runtime/no-compiler.c | $(WASM) $(GENERATED)
	$(WASM_CC) $(CPPFLAGS) $(WASM_FLAGS) $(WARN) -c $< -o $@

$(WASM) $(WASM)/parse:
	mkdir -p $@

-include $(wildcard $(WASM)/*.d $(WASM)/parse/*.d)
