#include "internal.h"
#include "instructions.inc"

typedef struct {
    ta_compilation *compilation;
    const ta_tokens *source;
    uint32_t source_index;
    uint32_t position;
} ta_reader;

typedef struct {
    uint32_t source;
    uint32_t target;
    ta_bytes original;
    ta_bytes name;
} ta_import;

typedef struct {
    ta_function functions[TA_MAX_FUNCTIONS];
    ta_import imports[TA_MAX_FUNCTIONS];
    ta_tokens *sources;
    uint32_t function_count;
    uint32_t import_count;
    ta_buffer data;
    ta_buffer code;
} ta_program;

typedef struct {
    ta_bytes name;
    uint32_t slot;
    uint8_t type;
    bool writable;
} ta_binding;

typedef struct {
    ta_function *function;
    ta_binding bindings[TA_MAX_LOCALS];
    uint32_t binding_count;
    ta_program *program;
    ta_writer writer;
} ta_body;

enum { TA_GROUP, TA_FUNCTION_CALL, TA_UNARY, TA_BINARY };

typedef struct {
    uint8_t kind;
    uint8_t opcode;
    uint8_t precedence;
    uint32_t base;
    uint32_t function;
    uint32_t commas;
} ta_operator;

typedef struct {
    ta_operator operators[TA_MAX_LOCALS];
    uint8_t types[TA_MAX_LOCALS];
    uint32_t count;
    uint32_t depth;
    bool wants_operand;
} ta_expression;

static ta_token ta_peek(const ta_reader *reader)
{
    if (reader->position < reader->source->count)
        return reader->source->tokens[reader->position];
    return (ta_token){.offset = (uint32_t)reader->compilation->request->sources[reader->source_index].text.length};
}

static bool ta_is(ta_token token, const char *spelling)
{
    return ta_equal(token.text, ta_text(spelling));
}

static bool ta_take(ta_reader *reader, const char *spelling)
{
    if (!ta_is(ta_peek(reader), spelling)) return false;
    ++reader->position;
    return true;
}

static bool ta_error(ta_reader *reader, const char *message)
{
    ta_fail(reader->compilation, TA_TINYSCRIPT_UNSUPPORTED,
            (ta_tinyscript_diagnostic){message, reader->source_index, ta_peek(reader).offset});
    return false;
}

static bool ta_expect(ta_reader *reader, const char *spelling)
{
    return ta_take(reader, spelling) || ta_error(reader, "unexpected token in supported syntax");
}

static bool ta_identifier(ta_reader *reader, ta_bytes *name)
{
    static const char *const reserved[] = {
        "if", "else", "return", "while", "function", "import", "export", "let", "const",
        "true", "false", "var", "break", "continue", "class", "new", "this", "super",
        "await", "yield", "null", "throw", "try", "for", "switch", "with", "debugger", "enum",
    };
    ta_token token = ta_peek(reader);
    if (token.kind != TA_WORD || token.text.length == 0) return ta_error(reader, "expected identifier");
    for (size_t index = 0; index < sizeof reserved / sizeof reserved[0]; ++index)
        if (ta_is(token, reserved[index])) return ta_error(reader, "reserved word in binding");
    ++reader->position;
    *name = token.text;
    return true;
}

static uint8_t ta_annotation(ta_reader *reader, uint8_t fallback, bool *arguments)
{
    if (!ta_take(reader, ":")) return fallback;
    if (ta_take(reader, "number")) return TA_NUMBER;
    if (ta_take(reader, "boolean")) return TA_BOOLEAN;
    if (ta_take(reader, "void")) return TA_VOID;
    if (arguments != NULL && ta_take(reader, "string")) {
        if (ta_expect(reader, "[") && ta_expect(reader, "]")) {
            *arguments = true;
            return TA_VOID;
        }
    }
    ta_error(reader, "only erasable number, boolean, void and main string[] annotations are supported");
    return TA_VOID;
}

static bool ta_line_break(const ta_reader *reader)
{
    if (reader->position == 0 || reader->position >= reader->source->count) return false;
    ta_token previous = reader->source->tokens[reader->position - 1];
    size_t start = previous.offset + previous.text.length;
    size_t end = ta_peek(reader).offset;
    ta_bytes bytes = reader->compilation->request->sources[reader->source_index].text;
    for (size_t index = start; index < end; ++index)
        if (bytes.data[index] == '\n' || bytes.data[index] == '\r') return true;
    return false;
}

static bool ta_end_statement(ta_reader *reader)
{
    return ta_take(reader, ";") || ta_is(ta_peek(reader), "}") ||
        ta_peek(reader).text.length == 0 || ta_line_break(reader) ||
        ta_error(reader, "expected a semicolon or line break");
}

static bool ta_signature(ta_reader *reader, ta_function *function)
{
    if (!ta_identifier(reader, &function->name) || !ta_expect(reader, "(")) return false;
    while (!ta_take(reader, ")")) {
        uint32_t index = function->parameter_count;
        if (index >= TA_MAX_PARAMETERS) return ta_error(reader, "too many parameters");
        if (!ta_identifier(reader, &function->parameters[index])) return false;
        for (uint32_t previous = 0; previous < index; ++previous)
            if (ta_equal(function->parameters[previous], function->parameters[index]))
                return ta_error(reader, "duplicate parameter");
        bool arguments = false;
        uint8_t type = ta_annotation(reader, TA_NUMBER, &arguments);
        if (reader->compilation->status != TA_TINYSCRIPT_OK) return false;
        if (arguments) {
            if (index != 0 || !ta_equal(function->name, ta_text("main")) || !ta_expect(reader, ")"))
                return ta_error(reader, "only main takes a single string[] parameter");
            function->arguments_main = true;
            break;
        }
        if (type == TA_VOID) return ta_error(reader, "void is not a parameter type");
        function->parameter_types[index] = type;
        ++function->parameter_count;
        if (!ta_take(reader, ",")) {
            if (!ta_expect(reader, ")")) return false;
            break;
        }
    }
    if (function->parameter_count == 1 && function->exported &&
        ta_equal(function->name, ta_text("main")) &&
        ta_equal(function->parameters[0], ta_text("args"))) {
        function->arguments_main = true;
        function->parameter_count = 0;
    }
    function->result_type = ta_annotation(reader, 0, NULL);
    if (reader->compilation->status != TA_TINYSCRIPT_OK || !ta_expect(reader, "{")) return false;
    function->body = reader->position;
    uint32_t depth = 1;
    while (reader->position < reader->source->count) {
        if (ta_take(reader, "{")) {
            ++depth;
        } else if (ta_take(reader, "}")) {
            if (--depth == 0) {
                function->end = reader->position - 1;
                if (function->result_type == 0) function->result_type = TA_VOID;
                return true;
            }
        } else if (ta_take(reader, "return")) {
            if (function->result_type == 0 && !ta_line_break(reader) &&
                !ta_is(ta_peek(reader), ";") && !ta_is(ta_peek(reader), "}"))
                function->result_type = TA_NUMBER;
        } else {
            ++reader->position;
        }
    }
    return ta_error(reader, "unterminated function body");
}

static uint32_t ta_import_source(ta_reader *reader)
{
    ta_token path = ta_peek(reader);
    if (path.kind != TA_LITERAL_STRING || path.text.length < 5 ||
        path.text.data[1] != '.' || path.text.data[2] != '/') return UINT32_MAX;
    ++reader->position;
    ta_bytes relative = {path.text.data + 3, path.text.length - 4};
    const ta_tinyscript_compile_request *request = reader->compilation->request;
    ta_bytes caller = request->sources[reader->source_index].name;
    size_t parent = caller.length;
    while (parent != 0 && caller.data[parent - 1] != '/')
        --parent;
    for (uint32_t index = 0; index < request->source_count; ++index) {
        ta_bytes name = request->sources[index].name;
        if (name.length >= parent && ta_equal((ta_bytes){name.data, parent}, (ta_bytes){caller.data, parent}) &&
            ta_equal((ta_bytes){name.data + parent, name.length - parent}, relative))
            return index;
    }
    return UINT32_MAX;
}

static bool ta_imports(ta_reader *reader, ta_program *program)
{
    if (!ta_expect(reader, "{")) return false;
    uint32_t start = program->import_count;
    while (!ta_take(reader, "}")) {
        if (program->import_count == TA_MAX_FUNCTIONS) return ta_error(reader, "too many imports");
        ta_import *item = &program->imports[program->import_count++];
        item->source = reader->source_index;
        if (!ta_identifier(reader, &item->original)) return false;
        item->name = item->original;
        if (ta_take(reader, "as") && !ta_identifier(reader, &item->name)) return false;
        if (!ta_take(reader, ",")) {
            if (!ta_expect(reader, "}")) return false;
            break;
        }
    }
    if (!ta_expect(reader, "from")) return false;
    uint32_t source = ta_import_source(reader);
    if (source == UINT32_MAX) return ta_error(reader, "import must name a supplied relative JS or TS file");
    for (uint32_t index = start; index < program->import_count; ++index)
        program->imports[index].target = source;
    return ta_end_statement(reader);
}

static uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name)
{
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (program->functions[index].source == source && ta_equal(program->functions[index].name, name))
            return index;
    return UINT32_MAX;
}

static bool ta_inventory(ta_compilation *compilation, ta_program *program)
{
    for (uint32_t index = 0; index < compilation->request->source_count; ++index) {
        ta_reader reader = {compilation, &program->sources[index], index, 0};
        while (reader.position < reader.source->count) {
            if (ta_take(&reader, ";")) continue;
            if (ta_take(&reader, "import")) {
                if (!ta_imports(&reader, program)) return false;
                continue;
            }
            bool exported = ta_take(&reader, "export");
            if (!ta_expect(&reader, "function")) return false;
            if (program->function_count == TA_MAX_FUNCTIONS) return ta_error(&reader, "too many functions");
            ta_function *function = &program->functions[program->function_count];
            function->source = index;
            function->exported = exported;
            if (!ta_signature(&reader, function)) return false;
            if (ta_find_function(program, index, function->name) != UINT32_MAX)
                return ta_error(&reader, "duplicate function");
            ++program->function_count;
        }
    }
    for (uint32_t index = 0; index < program->import_count; ++index) {
        ta_import item = program->imports[index];
        ta_reader reader = {compilation, &program->sources[item.source], item.source, 0};
        uint32_t function = ta_find_function(program, item.target, item.original);
        if (function == UINT32_MAX || !program->functions[function].exported)
            return ta_error(&reader, "import does not name an exported function");
        if (ta_find_function(program, item.source, item.name) != UINT32_MAX)
            return ta_error(&reader, "import shadows a function");
        for (uint32_t previous = 0; previous < index; ++previous)
            if (program->imports[previous].source == item.source &&
                ta_equal(program->imports[previous].name, item.name))
                return ta_error(&reader, "duplicate import");
    }
    return program->function_count != 0;
}

static uint32_t ta_callable(const ta_body *body, uint32_t source, ta_bytes name)
{
    uint32_t index = ta_find_function(body->program, source, name);
    if (index != UINT32_MAX) return index;
    for (uint32_t item = 0; item < body->program->import_count; ++item) {
        ta_import imported = body->program->imports[item];
        if (imported.source == source && ta_equal(imported.name, name))
            return ta_find_function(body->program, imported.target, imported.original);
    }
    return UINT32_MAX;
}

static ta_binding *ta_local(ta_body *body, ta_bytes name)
{
    uint32_t count = body->binding_count;
    while (count != 0)
        if (ta_equal(body->bindings[--count].name, name)) return &body->bindings[count];
    return NULL;
}

static bool ta_number(ta_token token, double *value)
{
    uint64_t mantissa = 0;
    uint64_t divisor = 1;
    bool fraction = false;
    for (size_t index = 0; index < token.text.length; ++index) {
        uint8_t digit = token.text.data[index];
        if (digit == '.') {
            fraction = true;
            continue;
        }
        if (mantissa > UINT64_C(900719925474099) || (fraction && divisor == UINT64_C(1000000000000000)))
            return false;
        mantissa = mantissa * 10 + (uint64_t)(digit - '0');
        if (fraction) divisor *= 10;
    }
    if (mantissa > UINT64_C(9007199254740992) ||
        (!fraction && token.text.length > 1 && token.text.data[0] == '0')) return false;
    *value = (double)mantissa / (double)divisor;
    return true;
}

static void ta_index_instruction(ta_writer *writer, uint8_t opcode, uint32_t index)
{
    ta_write_byte(writer, opcode);
    ta_write_unsigned(writer, index);
}

static bool ta_binary(ta_token token, ta_operator *operator)
{
    static const struct { const char *text; uint8_t opcode; uint8_t precedence; } choices[] = {
        {"*", TA_OP_F64_MUL, 4}, {"/", TA_OP_F64_DIV, 4},
        {"+", TA_OP_F64_ADD, 3}, {"-", TA_OP_F64_SUB, 3},
        {"<", TA_OP_F64_LT, 2}, {"<=", TA_OP_F64_LE, 2},
        {">", TA_OP_F64_GT, 2}, {">=", TA_OP_F64_GE, 2},
        {"===", TA_OP_F64_EQ, 1}, {"!==", TA_OP_F64_NE, 1},
    };
    for (size_t index = 0; index < sizeof choices / sizeof choices[0]; ++index) {
        if (!ta_is(token, choices[index].text)) continue;
        *operator = (ta_operator){.kind = TA_BINARY, .opcode = choices[index].opcode,
                                  .precedence = choices[index].precedence};
        return true;
    }
    return false;
}

static bool ta_reduce(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_operator operator = expression->operators[--expression->count];
    uint32_t operands = operator.kind == TA_UNARY ? 1 : 2;
    uint8_t input = operator.opcode == TA_OP_I32_EQZ ? TA_BOOLEAN : TA_NUMBER;
    if (expression->depth < operands) return ta_error(reader, "missing operand");
    for (uint32_t index = 0; index < operands; ++index)
        if (expression->types[--expression->depth] != input)
            return ta_error(reader, "operand types are outside the scalar profile");
    uint8_t output = (operator.opcode >= TA_OP_F64_EQ && operator.opcode <= TA_OP_F64_GE) ||
        operator.opcode == TA_OP_I32_EQZ ? TA_BOOLEAN : TA_NUMBER;
    expression->types[expression->depth++] = output;
    ta_write_byte(&body->writer, operator.opcode);
    return true;
}

static bool ta_flush(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    while (expression->count != 0 &&
           expression->operators[expression->count - 1].kind >= TA_UNARY)
        if (!ta_reduce(reader, body, expression)) return false;
    return true;
}

static bool ta_operand(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_token token = ta_peek(reader);
    if (token.kind == TA_LITERAL_NUMBER) {
        double value;
        if (!ta_number(token, &value)) return ta_error(reader, "number literal is outside the exact decimal input range");
        ta_write_byte(&body->writer, TA_OP_F64_CONST);
        ta_write_double(&body->writer, value);
        expression->types[expression->depth++] = TA_NUMBER;
        expression->wants_operand = false;
    } else if (ta_is(token, "true") || ta_is(token, "false")) {
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, ta_is(token, "true"));
        expression->types[expression->depth++] = TA_BOOLEAN;
        expression->wants_operand = false;
    } else if (ta_is(token, "-") || ta_is(token, "!") || ta_is(token, "(")) {
        expression->operators[expression->count++] = (ta_operator){
            .kind = ta_is(token, "(") ? TA_GROUP : TA_UNARY,
            .opcode = ta_is(token, "!") ? TA_OP_I32_EQZ : TA_OP_F64_NEG,
            .precedence = 5, .base = expression->depth,
        };
    } else if (token.kind == TA_WORD && token.text.length != 0) {
        ta_binding *local = ta_local(body, token.text);
        if (local != NULL) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, local->slot);
            expression->types[expression->depth++] = local->type;
            expression->wants_operand = false;
        } else {
            uint32_t function = ta_callable(body, reader->source_index, token.text);
            if (function == UINT32_MAX) return ta_error(reader, "unknown binding");
            ++reader->position;
            if (!ta_is(ta_peek(reader), "(")) return ta_error(reader, "functions may only be called directly");
            if (body->program->functions[function].arguments_main)
                return ta_error(reader, "command-line main cannot be called from guest code");
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_FUNCTION_CALL, .base = expression->depth, .function = function,
            };
        }
    } else {
        return ta_error(reader, "expected a scalar expression");
    }
    ++reader->position;
    return true;
}

static bool ta_close_expression(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (!ta_flush(reader, body, expression)) return false;
    if (expression->count == 0) return ta_error(reader, "unbalanced expression");
    ta_operator marker = expression->operators[--expression->count];
    if (marker.kind == TA_GROUP) {
        if (expression->wants_operand || expression->depth != marker.base + 1)
            return ta_error(reader, "parentheses must hold one expression");
    } else {
        const ta_function *function = &body->program->functions[marker.function];
        uint32_t count = expression->depth - marker.base;
        if ((expression->wants_operand && (count != 0 || marker.commas != 0)) ||
            (count != 0 && count != marker.commas + 1) || function->parameter_count != count)
            return ta_error(reader, "wrong argument count");
        for (uint32_t index = 0; index < count; ++index)
            if (function->parameter_types[index] != expression->types[marker.base + index])
                return ta_error(reader, "argument type does not match the parameter");
        expression->depth = marker.base;
        expression->types[expression->depth++] = function->result_type;
        ta_index_instruction(&body->writer, TA_OP_CALL, marker.function + TA_IMPORT_COUNT);
    }
    expression->wants_operand = false;
    ++reader->position;
    return true;
}

static bool ta_has_group(const ta_expression *expression)
{
    for (uint32_t index = 0; index < expression->count; ++index)
        if (expression->operators[index].kind < TA_UNARY) return true;
    return false;
}

static uint8_t ta_compile_expression(ta_reader *reader, ta_body *body)
{
    ta_expression expression = {.wants_operand = true};
    while (reader->position < reader->source->count) {
        if (expression.count >= TA_MAX_LOCALS || expression.depth >= TA_MAX_LOCALS) {
            ta_error(reader, "expression exceeds the workspace limit");
            return 0;
        }
        ta_token token = ta_peek(reader);
        bool has_group = ta_has_group(&expression);
        if (ta_is(token, ")") && has_group) {
            if (!ta_close_expression(reader, body, &expression)) return 0;
        } else if (expression.wants_operand) {
            if (!ta_operand(reader, body, &expression)) return 0;
        } else if (ta_is(token, ",") && has_group) {
            if (!ta_flush(reader, body, &expression)) return 0;
            ta_operator *marker = &expression.operators[expression.count - 1];
            if (marker->kind != TA_FUNCTION_CALL || expression.depth != marker->base + marker->commas + 1) {
                ta_error(reader, "comma is supported only between arguments");
                return 0;
            }
            ++marker->commas;
            ++reader->position;
            expression.wants_operand = true;
        } else {
            ta_operator operator;
            if (!ta_binary(token, &operator)) break;
            while (expression.count != 0 &&
                   expression.operators[expression.count - 1].kind >= TA_UNARY &&
                   expression.operators[expression.count - 1].precedence >= operator.precedence)
                if (!ta_reduce(reader, body, &expression)) return 0;
            expression.operators[expression.count++] = operator;
            expression.wants_operand = true;
            ++reader->position;
        }
    }
    if (expression.wants_operand || !ta_flush(reader, body, &expression) ||
        expression.count != 0 || expression.depth != 1) {
        ta_error(reader, "incomplete expression");
        return 0;
    }
    return expression.types[0];
}

typedef enum { TA_SCOPE_FUNCTION, TA_SCOPE_BLOCK, TA_SCOPE_IF, TA_SCOPE_ELSE, TA_SCOPE_WHILE } ta_scope_kind;
typedef struct { uint32_t binding_count; ta_scope_kind kind; } ta_scope;

static bool ta_declare(ta_reader *reader, ta_body *body, bool writable)
{
    ta_bytes name;
    if (!ta_identifier(reader, &name)) return false;
    if (ta_local(body, name) != NULL ||
        ta_callable(body, reader->source_index, name) != UINT32_MAX ||
        ta_equal(name, ta_text("console")) ||
        (body->function->arguments_main && ta_equal(name, body->function->parameters[0])))
        return ta_error(reader, "shadowing is outside the initial profile");
    uint8_t expected = ta_annotation(reader, 0, NULL);
    if (!ta_expect(reader, "=")) return false;
    uint8_t type = ta_compile_expression(reader, body);
    if (type != TA_NUMBER && type != TA_BOOLEAN) return ta_error(reader, "local must hold a number or boolean");
    if (expected != 0 && expected != type) return ta_error(reader, "local initializer type mismatch");
    ta_function *function = body->function;
    if (function->local_count >= TA_MAX_LOCALS - function->parameter_count)
        return ta_error(reader, "too many function locals");
    uint32_t slot = function->parameter_count + function->local_count;
    function->local_types[function->local_count++] = type;
    body->bindings[body->binding_count++] = (ta_binding){name, slot, type, writable};
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    return ta_end_statement(reader);
}

static bool ta_write_string(ta_reader *reader, ta_body *body)
{
    ta_token token = ta_peek(reader);
    if (token.kind != TA_LITERAL_STRING || token.text.length < 2)
        return ta_error(reader, "expected string literal");
    ++reader->position;
    ta_writer writer = {&body->program->data, false};
    size_t start = writer.output->length;
    for (size_t index = 1; index + 1 < token.text.length; ++index) {
        uint8_t byte = token.text.data[index];
        if (byte == '\\') {
            byte = token.text.data[++index];
            switch (byte) {
                case '\\': case '\'': case '"': break;
                case 'n': byte = '\n'; break;
                case 'r': byte = '\r'; break;
                case 't': byte = '\t'; break;
                default: return ta_error(reader, "unsupported string escape");
            }
        }
        ta_write_byte(&writer, byte);
    }
    if (writer.failed) return ta_error(reader, "literal data workspace exhausted");
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, (int32_t)start);
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, (int32_t)(writer.output->length - start));
    return true;
}

static bool ta_log(ta_reader *reader, ta_body *body)
{
    if (!ta_expect(reader, ".") || !ta_expect(reader, "log") || !ta_expect(reader, "(")) return false;
    uint32_t capability = TA_TINYSCRIPT_LOG_NUMBER;
    if (ta_peek(reader).kind == TA_LITERAL_STRING) {
        if (!ta_write_string(reader, body)) return false;
        capability = TA_TINYSCRIPT_LOG_TEXT;
    } else if (body->function->arguments_main &&
               ta_equal(ta_peek(reader).text, body->function->parameters[0])) {
        ++reader->position;
        if (!ta_expect(reader, ".") || !ta_expect(reader, "join") || !ta_expect(reader, "(") ||
            !ta_write_string(reader, body) || !ta_expect(reader, ")")) return false;
        capability = TA_TINYSCRIPT_LOG_ARGUMENTS;
    } else if (ta_compile_expression(reader, body) != TA_NUMBER) {
        return ta_error(reader, "console.log accepts one scalar number or literal string");
    }
    if (!ta_expect(reader, ")")) return false;
    ta_index_instruction(&body->writer, TA_OP_CALL, capability);
    return ta_end_statement(reader);
}

static bool ta_assignment(ta_reader *reader, ta_body *body, ta_binding *binding, uint8_t opcode)
{
    if (!binding->writable) return ta_error(reader, "cannot assign to const");
    reader->position += 2;
    if (opcode != 0) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, binding->slot);
    uint8_t type = ta_compile_expression(reader, body);
    if (type != binding->type || (opcode != 0 && type != TA_NUMBER))
        return ta_error(reader, "assignment type mismatch");
    if (opcode != 0) ta_write_byte(&body->writer, opcode);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, binding->slot);
    return ta_end_statement(reader);
}

static bool ta_simple_statement(ta_reader *reader, ta_body *body)
{
    if (ta_take(reader, ";")) return true;
    if (ta_take(reader, "const")) return ta_declare(reader, body, false);
    if (ta_take(reader, "let")) return ta_declare(reader, body, true);
    if (ta_take(reader, "console")) return ta_log(reader, body);
    if (ta_take(reader, "return")) {
        uint8_t expected = body->function->result_type;
        bool empty = ta_line_break(reader) || ta_is(ta_peek(reader), ";") || ta_is(ta_peek(reader), "}");
        uint8_t type = empty ? TA_VOID : ta_compile_expression(reader, body);
        if (type != expected || (!empty && type == TA_VOID)) return ta_error(reader, "return type mismatch");
        ta_write_byte(&body->writer, TA_OP_RETURN);
        return ta_end_statement(reader);
    }
    ta_binding *binding = ta_local(body, ta_peek(reader).text);
    if (binding != NULL && reader->position + 1 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 1];
        if (ta_is(next, "=")) return ta_assignment(reader, body, binding, 0);
        if (ta_is(next, "+=")) return ta_assignment(reader, body, binding, TA_OP_F64_ADD);
        if (ta_is(next, "-=")) return ta_assignment(reader, body, binding, TA_OP_F64_SUB);
        if (ta_is(next, "*=")) return ta_assignment(reader, body, binding, TA_OP_F64_MUL);
        if (ta_is(next, "/=")) return ta_assignment(reader, body, binding, TA_OP_F64_DIV);
    }
    uint8_t type = ta_compile_expression(reader, body);
    if (type == 0) return false;
    if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return ta_end_statement(reader);
}

static void ta_empty_block(ta_writer *writer, uint8_t opcode)
{
    ta_write_byte(writer, opcode);
    ta_write_byte(writer, TA_VOID);
}

static bool ta_condition(ta_reader *reader, ta_body *body)
{
    if (!ta_expect(reader, "(")) return false;
    uint8_t type = ta_compile_expression(reader, body);
    if (type != TA_BOOLEAN)
        return ta_error(reader, "condition must be boolean in the initial profile");
    return ta_expect(reader, ")") && ta_expect(reader, "{");
}

static bool ta_block_start(ta_reader *reader, ta_body *body, ta_scope_kind *kind)
{
    if (ta_take(reader, "{")) {
        *kind = TA_SCOPE_BLOCK;
        ta_empty_block(&body->writer, TA_OP_BLOCK);
    } else if (ta_take(reader, "if")) {
        if (!ta_condition(reader, body)) return false;
        *kind = TA_SCOPE_IF;
        ta_empty_block(&body->writer, TA_OP_IF);
    } else if (ta_take(reader, "while")) {
        *kind = TA_SCOPE_WHILE;
        ta_empty_block(&body->writer, TA_OP_BLOCK);
        ta_empty_block(&body->writer, TA_OP_LOOP);
        if (!ta_condition(reader, body)) return false;
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        ta_index_instruction(&body->writer, TA_OP_BR_IF, 1);
    }
    return true;
}

static bool ta_block_end(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    body->binding_count = scope->binding_count;
    if (scope->kind == TA_SCOPE_IF && ta_take(reader, "else")) {
        if (!ta_expect(reader, "{")) return false;
        ta_write_byte(&body->writer, TA_OP_ELSE);
        scope->kind = TA_SCOPE_ELSE;
        return true;
    }
    if (scope->kind == TA_SCOPE_WHILE) {
        ta_index_instruction(&body->writer, TA_OP_BR, 0);
        ta_write_byte(&body->writer, TA_OP_END);
    }
    ta_write_byte(&body->writer, TA_OP_END);
    scope->kind = TA_SCOPE_FUNCTION;
    return true;
}

static bool ta_compile_body(ta_reader *reader, ta_body *body)
{
    ta_scope scopes[TA_MAX_LOCALS] = {{0, TA_SCOPE_FUNCTION}};
    uint32_t depth = 1;
    ta_function *function = body->function;
    for (uint32_t index = 0; index < function->parameter_count; ++index) {
        if (ta_equal(function->parameters[index], ta_text("console")))
            return ta_error(reader, "parameter shadows host capability");
        body->bindings[body->binding_count++] = (ta_binding){
            function->parameters[index], index, function->parameter_types[index], true,
        };
    }
    while (reader->position < function->end) {
        if (ta_take(reader, "}")) {
            if (depth < 2 || !ta_block_end(reader, body, &scopes[depth - 1])) return false;
            if (scopes[depth - 1].kind == TA_SCOPE_FUNCTION) --depth;
            continue;
        }
        ta_scope_kind kind = TA_SCOPE_FUNCTION;
        if (!ta_block_start(reader, body, &kind)) return false;
        if (kind == TA_SCOPE_FUNCTION) {
            if (!ta_simple_statement(reader, body)) return false;
        } else {
            if (depth == TA_MAX_LOCALS) return ta_error(reader, "too many nested blocks");
            scopes[depth++] = (ta_scope){body->binding_count, kind};
        }
    }
    if (depth != 1) return ta_error(reader, "unfinished block");
    if (function->result_type != TA_VOID) ta_write_byte(&body->writer, TA_OP_UNREACHABLE);
    ta_write_byte(&body->writer, TA_OP_END);
    return !body->writer.failed;
}

static bool ta_compile_program(ta_compilation *compilation, ta_program *program)
{
    for (uint32_t index = 0; index < program->function_count; ++index) {
        ta_function *function = &program->functions[index];
        ta_reader reader = {compilation, &program->sources[function->source], function->source, function->body};
        ta_body body = {.function = function, .program = program, .writer = {&program->code, false}};
        size_t start = program->code.length;
        if (!ta_compile_body(&reader, &body)) return false;
        function->code = (ta_bytes){program->code.data + start, program->code.length - start};
    }
    return true;
}

ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result)
{
    if (request == NULL || result == NULL || request->source_count == 0 ||
        request->source_count > TA_MAX_FUNCTIONS || request->entry_source >= request->source_count ||
        request->sources == NULL || request->workspace.data == NULL || result->image.data == NULL)
        return TA_TINYSCRIPT_INVALID;
    result->image.length = 0;
    result->diagnostic = (ta_tinyscript_diagnostic){0};
    ta_compilation compilation = {
        request, &result->diagnostic,
        {request->workspace.data, request->workspace.capacity, 0}, TA_TINYSCRIPT_OK,
    };
    ta_program *program = ta_allocate(&compilation.arena, sizeof *program, _Alignof(ta_program));
    if (program == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program, sizeof *program);
    size_t sources_size = (size_t)request->source_count * sizeof(ta_tokens);
    program->sources = ta_allocate(&compilation.arena, sources_size, _Alignof(ta_tokens));
    if (program->sources == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program->sources, sources_size);
    if (!ta_scan(&compilation, program->sources) || !ta_inventory(&compilation, program))
        return compilation.status != TA_TINYSCRIPT_OK ? compilation.status : TA_TINYSCRIPT_LIMIT;
    size_t available = compilation.arena.capacity - compilation.arena.used;
    size_t capacity = available / 4;
    if (capacity > result->image.capacity) capacity = result->image.capacity;
    if (capacity > INT32_MAX) capacity = INT32_MAX;
    program->code = (ta_buffer){ta_allocate(&compilation.arena, capacity, 1), capacity, 0};
    program->data = (ta_buffer){ta_allocate(&compilation.arena, capacity, 1), capacity, 0};
    if (program->data.data == NULL || !ta_compile_program(&compilation, program))
        return compilation.status != TA_TINYSCRIPT_OK ? compilation.status : TA_TINYSCRIPT_LIMIT;
    ta_image image = {program->functions, program->function_count, request->entry_source,
                      {program->data.data, program->data.length}, request->debug != 0};
    if (!ta_emit(&image, &result->image, &compilation.arena)) {
        result->image.length = 0;
        return TA_TINYSCRIPT_LIMIT;
    }
    return TA_TINYSCRIPT_OK;
}
