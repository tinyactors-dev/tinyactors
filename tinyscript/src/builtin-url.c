/* The URL standard's URL and URLSearchParams (d-web-platform): the basic URL parser with its state
 * overrides, the host parser (domains, IPv4, IPv6 and opaque hosts), the serializer, and the
 * application/x-www-form-urlencoded parser and serializer.
 *
 * A URL object keeps its serialization only, a string: every getter and setter parses it again
 * into a record in the heap arena, and a setter serializes the changed record back. The
 * serialization of a URL parses to the same record, so the string is the whole state. Its
 * URLSearchParams is made at its first read and keeps no list of its own: it reads the URL's
 * query, and writes it back serialized, as the standard's update steps do. A URLSearchParams of
 * its own keeps its list as one string: each name and value is its length in two units, then its
 * units.
 *
 * A host with a character outside ASCII, or a label that starts with xn--, needs the UTS 46
 * mapping and validation tables (IDNA), which are not built: such a host is refused as
 * unsupported, by name, never parsed wrong. */
#include "builtin.h"

enum ta_url_result { TA_URL_OK, TA_URL_FAILURE, TA_URL_ERROR };

/* The basic URL parser's states (URL standard 4.4). */
enum ta_url_state {
    TA_URL_NO_OVERRIDE, TA_URL_SCHEME_START, TA_URL_SCHEME, TA_URL_NO_SCHEME, TA_URL_SPECIAL_RELATIVE_OR_AUTHORITY,
    TA_URL_PATH_OR_AUTHORITY, TA_URL_RELATIVE, TA_URL_RELATIVE_SLASH, TA_URL_SPECIAL_AUTHORITY_SLASHES,
    TA_URL_SPECIAL_AUTHORITY_IGNORE_SLASHES, TA_URL_AUTHORITY, TA_URL_HOST, TA_URL_HOSTNAME, TA_URL_PORT, TA_URL_FILE,
    TA_URL_FILE_SLASH, TA_URL_FILE_HOST, TA_URL_PATH_START, TA_URL_PATH, TA_URL_OPAQUE_PATH, TA_URL_QUERY, TA_URL_FRAGMENT
};

/* The percent-encode sets (URL standard 1.3), each a superset of the one before. */
enum ta_url_encode_set {
    TA_URL_C0_CONTROL, TA_URL_FRAGMENT_SET, TA_URL_QUERY_SET, TA_URL_SPECIAL_QUERY_SET, TA_URL_PATH_SET, TA_URL_USERINFO_SET,
    TA_URL_COMPONENT_SET, TA_URL_FORM_SET
};

static const int32_t ta_url_eof = -1;

/* ASCII text that grows in the heap arena. */
typedef struct {
    uint8_t *data;
    uint32_t length, capacity;
} ta_url_text;

/* Code points that grow in the heap arena. */
typedef struct {
    uint32_t *data;
    uint32_t length, capacity;
} ta_url_points;

/* A URL record (URL standard 4.1). Every component is ASCII once parsed. The host is kept
 * serialized: a domain, an IPv4 address, an IPv6 address in brackets, or an opaque host; the
 * empty host is has_host with no text. A path that is not opaque is kept serialized, each of its
 * segments after a slash: its segments are the slashes it holds. */
typedef struct {
    ta_url_text scheme, username, password, host, path, query, fragment;
    int32_t port; /* -1 for null. */
    bool has_host, has_query, has_fragment, opaque;
} ta_url_record;

typedef struct {
    ta_tinyscript_executor *state;
} ta_url_context;

static bool ta_url_reserve(ta_url_context *context, ta_url_text *text, uint32_t more)
{
    if (text->length + more <= text->capacity) return true;
    uint32_t capacity = text->capacity ? text->capacity : 16;
    while (capacity < text->length + more) capacity *= 2;
    uint8_t *data = ta_allocate(ta_heap_arena(context->state), capacity, 1);
    if (!data) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
    if (text->length) ta_copy(data, text->data, text->length);
    text->data = data;
    text->capacity = capacity;
    return true;
}

static bool ta_url_put(ta_url_context *context, ta_url_text *text, uint32_t byte)
{
    if (!ta_url_reserve(context, text, 1)) return false;
    text->data[text->length++] = (uint8_t)byte;
    return true;
}

static bool ta_url_append(ta_url_context *context, ta_url_text *text, ta_bytes bytes)
{
    if (!ta_url_reserve(context, text, (uint32_t)bytes.length)) return false;
    if (bytes.length) ta_copy(text->data + text->length, bytes.data, bytes.length);
    text->length += (uint32_t)bytes.length;
    return true;
}

static ta_bytes ta_url_bytes(const ta_url_text *text)
{
    return (ta_bytes){text->data, text->length};
}

static bool ta_url_point(ta_url_context *context, ta_url_points *points, uint32_t code_point)
{
    if (points->length == points->capacity) {
        uint32_t capacity = points->capacity ? 2 * points->capacity : 16;
        uint32_t *data = ta_allocate(ta_heap_arena(context->state), (size_t)capacity * sizeof *data, _Alignof(uint32_t));
        if (!data) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
        if (points->length) ta_copy(data, points->data, (size_t)points->length * sizeof *data);
        points->data = data;
        points->capacity = capacity;
    }
    points->data[points->length++] = code_point;
    return true;
}

static bool ta_url_alpha(int32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool ta_url_digit(int32_t c) { return c >= '0' && c <= '9'; }
static bool ta_url_hex(int32_t c) { return ta_url_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static uint32_t ta_url_lower(uint32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* The code point at the units' index *at as a USVString reads it (a lone surrogate is U+FFFD);
 * *at moves past it. */
static uint32_t ta_url_next_point(ta_bytes units, size_t *at)
{
    size_t count = units.length / 2, i = *at;
    uint32_t unit = (uint32_t)units.data[2 * i] | (uint32_t)units.data[2 * i + 1] << 8;
    *at = i + 1;
    if (unit < 0xD800 || unit > 0xDFFF) return unit;
    if (unit <= 0xDBFF && i + 1 < count) {
        uint32_t trail = (uint32_t)units.data[2 * i + 2] | (uint32_t)units.data[2 * i + 3] << 8;
        if (trail >= 0xDC00 && trail <= 0xDFFF) {
            *at = i + 2;
            return 0x10000 + ((unit - 0xD800) << 10) + (trail - 0xDC00);
        }
    }
    return 0xFFFD;
}

static uint32_t ta_url_hex_value(uint32_t c)
{
    return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
}

/* Whether the percent-encode set holds the code point. */
static bool ta_url_encoded(uint32_t c, enum ta_url_encode_set set)
{
    if (c < 0x20 || c > 0x7E) return true;
    if (set == TA_URL_C0_CONTROL) return false;
    if (set == TA_URL_FRAGMENT_SET) return c == ' ' || c == '"' || c == '<' || c == '>' || c == '`';
    if (c == ' ' || c == '"' || c == '#' || c == '<' || c == '>') return true;
    if (set == TA_URL_QUERY_SET) return false;
    if (set == TA_URL_SPECIAL_QUERY_SET) return c == '\'';
    if (c == '?' || c == '^' || c == '`' || c == '{' || c == '}') return true;
    if (set == TA_URL_PATH_SET) return false;
    if (c == '/' || c == ':' || c == ';' || c == '=' || c == '@' || (c >= '[' && c <= ']') || c == '|') return true;
    if (set == TA_URL_USERINFO_SET) return false;
    if ((c >= '$' && c <= '&') || c == '+' || c == ',') return true;
    if (set == TA_URL_COMPONENT_SET) return false;
    return c == '!' || (c >= '\'' && c <= ')') || c == '~';
}

/* An encode set and a code point: a percent-encode's arguments. */
typedef struct {
    uint32_t code_point;
    enum ta_url_encode_set set;
} ta_url_encoding;

/* The code point's UTF-8 into bytes; its length. */
static size_t ta_url_utf8_bytes(uint32_t c, uint8_t bytes[4])
{
    size_t length = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    if (length == 1) {
        bytes[0] = (uint8_t)c;
        return 1;
    }
    static const uint8_t leads[] = {0, 0, 0xC0, 0xE0, 0xF0};
    for (size_t index = length - 1; index > 0; --index) {
        bytes[index] = (uint8_t)(0x80 | (c & 0x3F));
        c >>= 6;
    }
    bytes[0] = (uint8_t)(leads[length] | c);
    return length;
}

/* UTF-8 percent-encode (URL standard 1.3): the code point as is, or each byte of its UTF-8 as %XX. */
static bool ta_url_encode(ta_url_context *context, ta_url_text *text, ta_url_encoding encoding)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t c = encoding.code_point;
    if (!ta_url_encoded(c, encoding.set)) return ta_url_put(context, text, c);
    uint8_t bytes[4];
    size_t length = ta_url_utf8_bytes(c, bytes);
    for (size_t index = 0; index < length; ++index) {
        uint8_t byte[3] = {'%', (uint8_t)hex[bytes[index] >> 4], (uint8_t)hex[bytes[index] & 15]};
        if (!ta_url_append(context, text, (ta_bytes){byte, 3})) return false;
    }
    return true;
}

/* The special schemes and their default ports (URL standard 4.2); -2 for no special scheme. */
static int32_t ta_url_default_port(ta_bytes scheme)
{
    if (ta_equal(scheme, ta_text("http")) || ta_equal(scheme, ta_text("ws"))) return 80;
    if (ta_equal(scheme, ta_text("https")) || ta_equal(scheme, ta_text("wss"))) return 443;
    if (ta_equal(scheme, ta_text("ftp"))) return 21;
    if (ta_equal(scheme, ta_text("file"))) return -1;
    return -2;
}

static bool ta_url_special(const ta_url_record *url)
{
    return ta_url_default_port(ta_url_bytes(&url->scheme)) != -2;
}

/* --- Hosts (URL standard 3) ------------------------------------------------------------------ */

static bool ta_url_forbidden_host(uint32_t c)
{
    return c == 0 || c == '\t' || c == '\n' || c == '\r' || c == ' ' || c == '#' || c == '/' || c == ':' || c == '<' ||
        c == '>' || c == '?' || c == '@' || c == '[' || c == '\\' || c == ']' || c == '^' || c == '|';
}

static bool ta_url_forbidden_domain(uint32_t c)
{
    return ta_url_forbidden_host(c) || c <= 0x1F || c == '%' || c == 0x7F;
}

/* The points [from, to) of a host's input. */
typedef struct {
    const uint32_t *data;
    uint32_t length;
} ta_url_span;

static int32_t ta_url_at(ta_url_span span, uint32_t pointer)
{
    return pointer < span.length ? (int32_t)span.data[pointer] : ta_url_eof;
}

/* The IPv6 parser (URL standard 3.5) into eight pieces. */
static bool ta_url_ipv6_pieces(ta_url_span input, uint16_t address[8])
{
    for (int i = 0; i < 8; ++i) address[i] = 0;
    int piece = 0, compress = -1;
    uint32_t pointer = 0;
    int32_t c = input.length ? (int32_t)input.data[0] : ta_url_eof;
    if (c == ':') {
        if (ta_url_at(input, 1) != ':') return false;
        pointer += 2;
        compress = ++piece;
    }
    while (ta_url_at(input, pointer) != ta_url_eof) {
        if (piece == 8) return false;
        if (ta_url_at(input, pointer) == ':') {
            if (compress != -1) return false;
            ++pointer;
            compress = ++piece;
            continue;
        }
        uint32_t value = 0, length = 0;
        while (length < 4 && ta_url_hex(ta_url_at(input, pointer))) {
            value = value * 16 + ta_url_hex_value((uint32_t)ta_url_at(input, pointer));
            ++pointer;
            ++length;
        }
        if (ta_url_at(input, pointer) == '.') {
            if (length == 0) return false;
            pointer -= length;
            if (piece > 6) return false;
            int seen = 0;
            while (ta_url_at(input, pointer) != ta_url_eof) {
                int32_t ipv4 = -1;
                if (seen > 0) {
                    if (ta_url_at(input, pointer) == '.' && seen < 4) ++pointer;
                    else return false;
                }
                if (!ta_url_digit(ta_url_at(input, pointer))) return false;
                while (ta_url_digit(ta_url_at(input, pointer))) {
                    int32_t number = ta_url_at(input, pointer) - '0';
                    if (ipv4 == -1) ipv4 = number;
                    else if (ipv4 == 0) return false;
                    else ipv4 = ipv4 * 10 + number;
                    if (ipv4 > 255) return false;
                    ++pointer;
                }
                address[piece] = (uint16_t)(address[piece] * 0x100 + ipv4);
                ++seen;
                if (seen == 2 || seen == 4) ++piece;
            }
            if (seen != 4) return false;
            break;
        }
        if (ta_url_at(input, pointer) == ':') {
            ++pointer;
            if (ta_url_at(input, pointer) == ta_url_eof) return false;
        } else if (ta_url_at(input, pointer) != ta_url_eof) return false;
        address[piece++] = (uint16_t)value;
    }
    if (compress != -1) {
        int swaps = piece - compress;
        piece = 7;
        while (piece != 0 && swaps > 0) {
            uint16_t swap = address[piece];
            address[piece] = address[compress + swaps - 1];
            address[compress + swaps - 1] = swap;
            --piece;
            --swaps;
        }
    } else if (piece != 8) return false;
    return true;
}

/* The IPv6 serializer (URL standard 3.6), in brackets: the first longest run of two or more zero
 * pieces compressed to ::, the others in lower-case hexadecimal. */
static bool ta_url_ipv6(ta_url_context *context, ta_url_text *host, const uint16_t address[8])
{
    static const char hex[] = "0123456789abcdef";
    int compress = -1, best = 1;
    for (int i = 0; i < 8;) {
        int run = 0;
        while (i + run < 8 && address[i + run] == 0) ++run;
        if (run > best) {
            best = run;
            compress = i;
        }
        i += run ? run : 1;
    }
    if (!ta_url_put(context, host, '[')) return false;
    bool ignore = false;
    for (int i = 0; i < 8; ++i) {
        if (ignore && address[i] == 0) continue;
        ignore = false;
        if (compress == i) {
            if (!ta_url_append(context, host, i == 0 ? ta_text("::") : ta_text(":"))) return false;
            ignore = true;
            continue;
        }
        char digits[4];
        int count = 0;
        for (uint32_t value = address[i]; count == 0 || value; value >>= 4) digits[count++] = hex[value & 15];
        while (count) if (!ta_url_put(context, host, (uint8_t)digits[--count])) return false;
        if (i != 7 && !ta_url_put(context, host, ':')) return false;
    }
    return ta_url_put(context, host, ']');
}

/* The IPv4 number parser (URL standard 3.5): a part in decimal, 0x hexadecimal or 0 octal, as a
 * double (no part that fits passes 2^53); false for one that is not a number. */
static bool ta_url_ipv4_number(ta_url_span part, double *number)
{
    if (part.length == 0) return false;
    uint32_t radix = 10, start = 0;
    if (part.length >= 2 && part.data[0] == '0' && (part.data[1] == 'x' || part.data[1] == 'X')) {
        radix = 16;
        start = 2;
    } else if (part.length >= 2 && part.data[0] == '0') {
        radix = 8;
        start = 1;
    }
    double value = 0;
    for (uint32_t i = start; i < part.length; ++i) {
        uint32_t c = part.data[i];
        uint32_t digit;
        if (radix == 16 && ta_url_hex((int32_t)c)) digit = ta_url_hex_value(c);
        else if (c >= '0' && c < '0' + (radix == 16 ? 10 : radix)) digit = c - '0';
        else return false;
        value = value * radix + digit;
        if (value > 1e15) value = 1e15; /* Past any address: the part fails the range checks. */
    }
    *number = value;
    return true;
}

/* The ends-in-a-number checker (URL standard 3.5). */
static bool ta_url_ends_in_number(ta_url_span domain)
{
    uint32_t end = domain.length;
    if (end && domain.data[end - 1] == '.') --end; /* An empty last label is dropped. */
    uint32_t start = end;
    while (start && domain.data[start - 1] != '.') --start;
    if (start == end) return false;
    bool digits = true;
    for (uint32_t i = start; i < end; ++i) digits = digits && ta_url_digit((int32_t)domain.data[i]);
    if (digits) return true;
    double number;
    return ta_url_ipv4_number((ta_url_span){domain.data + start, end - start}, &number);
}

/* The IPv4 parser (URL standard 3.5) and its serialization; TA_URL_FAILURE for none. */
static int ta_url_ipv4(ta_url_context *context, ta_url_text *host, ta_url_span domain)
{
    double numbers[4];
    uint32_t count = 0, start = 0, length = domain.length;
    if (length && domain.data[length - 1] == '.' && length > 1) --length;
    for (uint32_t i = 0; i <= length; ++i) {
        if (i < length && domain.data[i] != '.') continue;
        if (count == 4) return TA_URL_FAILURE;
        if (!ta_url_ipv4_number((ta_url_span){domain.data + start, i - start}, &numbers[count++])) return TA_URL_FAILURE;
        start = i + 1;
    }
    for (uint32_t i = 0; i + 1 < count; ++i)
        if (numbers[i] > 255) return TA_URL_FAILURE;
    double limit = 1;
    for (uint32_t i = 0; i < 5 - count; ++i) limit *= 256;
    if (numbers[count - 1] >= limit) return TA_URL_FAILURE;
    double address = numbers[count - 1];
    double scale = 16777216;
    for (uint32_t i = 0; i + 1 < count; ++i, scale /= 256) address += numbers[i] * scale;
    uint32_t value = (uint32_t)address;
    for (int shift = 24; shift >= 0; shift -= 8) {
        uint8_t digits[4];
        size_t n = ta_number_ascii((double)((value >> shift) & 255), digits);
        if (!ta_url_append(context, host, (ta_bytes){digits, n}) || (shift && !ta_url_put(context, host, '.'))) return TA_URL_ERROR;
    }
    return TA_URL_OK;
}

/* Whether the host's input is special: a domain or an IPv4 address, not an opaque host. */
typedef struct {
    ta_url_span input;
    bool special;
} ta_url_host_input;

/* The host parser (URL standard 3.5) into host, serialized. */
static int ta_url_host(ta_url_context *context, ta_url_text *host, ta_url_host_input input)
{
    ta_url_span span = input.input;
    host->length = 0;
    if (span.length && span.data[0] == '[') {
        if (span.data[span.length - 1] != ']') return TA_URL_FAILURE;
        uint16_t address[8];
        if (!ta_url_ipv6_pieces((ta_url_span){span.data + 1, span.length - 2}, address)) return TA_URL_FAILURE;
        return ta_url_ipv6(context, host, address) ? TA_URL_OK : TA_URL_ERROR;
    }
    if (!input.special) { /* The opaque-host parser. */
        for (uint32_t i = 0; i < span.length; ++i)
            if (ta_url_forbidden_host(span.data[i])) return TA_URL_FAILURE;
        for (uint32_t i = 0; i < span.length; ++i)
            if (!ta_url_encode(context, host, (ta_url_encoding){span.data[i], TA_URL_C0_CONTROL})) return TA_URL_ERROR;
        return TA_URL_OK;
    }
    /* The domain: the input's UTF-8 percent-decoded, then decoded as UTF-8; a byte past ASCII makes
     * a character past it (or U+FFFD), which the ASCII path below does not take. */
    ta_url_points domain = {0};
    bool ascii = true;
    for (uint32_t i = 0; i < span.length; ++i) {
        uint32_t c = span.data[i];
        if (c == '%' && i + 2 < span.length && ta_url_hex((int32_t)span.data[i + 1]) && ta_url_hex((int32_t)span.data[i + 2])) {
            c = ta_url_hex_value(span.data[i + 1]) * 16 + ta_url_hex_value(span.data[i + 2]);
            i += 2;
        }
        if (c >= 0x80) ascii = false;
        if (!ta_url_point(context, &domain, c)) return TA_URL_ERROR;
    }
    /* Domain to ASCII (URL standard 3.5) with beStrict false: an ASCII domain none of whose labels
     * starts with xn-- maps to itself in lower case; any other needs UTS 46's tables. */
    for (uint32_t i = 0; i < domain.length; ++i) domain.data[i] = ta_url_lower(domain.data[i]);
    for (uint32_t i = 0; ascii && i + 3 < domain.length; ++i)
        if ((i == 0 || domain.data[i - 1] == '.') && domain.data[i] == 'x' && domain.data[i + 1] == 'n' && domain.data[i + 2] == '-' &&
            domain.data[i + 3] == '-') ascii = false;
    if (!ascii) {
        ta_unsupported(context->state, "a URL host that needs IDNA (a character past ASCII or an xn-- label)");
        return TA_URL_ERROR;
    }
    if (domain.length == 0) return TA_URL_FAILURE;
    for (uint32_t i = 0; i < domain.length; ++i)
        if (ta_url_forbidden_domain(domain.data[i])) return TA_URL_FAILURE;
    ta_url_span ascii_domain = {domain.data, domain.length};
    if (ta_url_ends_in_number(ascii_domain)) return ta_url_ipv4(context, host, ascii_domain);
    for (uint32_t i = 0; i < domain.length; ++i)
        if (!ta_url_put(context, host, domain.data[i])) return TA_URL_ERROR;
    return TA_URL_OK;
}

/* --- The basic URL parser (URL standard 4.4) ------------------------------------------------- */

/* The parser's input, without leading and trailing C0 controls and spaces (unless a setter runs
 * it with a state override) and without ASCII tabs and newlines; the base, NULL for none. */
typedef struct {
    ta_url_span input;
    const ta_url_record *base;
    enum ta_url_state override;
} ta_url_input;

/* A Windows drive letter: an ASCII letter and : or |; normalized, : only. */
static bool ta_url_drive(ta_url_span span, bool normalized)
{
    return span.length == 2 && ta_url_alpha((int32_t)span.data[0]) && (span.data[1] == ':' || (!normalized && span.data[1] == '|'));
}

/* Whether the points from pointer start with a Windows drive letter. */
static bool ta_url_starts_with_drive(ta_url_span input, uint32_t pointer)
{
    if (pointer + 2 > input.length || !ta_url_drive((ta_url_span){input.data + pointer, 2}, false)) return false;
    int32_t third = ta_url_at(input, pointer + 2);
    return third == ta_url_eof || third == '/' || third == '\\' || third == '?' || third == '#';
}

/* The path's first segment, copied to storage, when it is two points long (all a drive letter
 * test reads); an empty span for any other. */
static ta_url_span ta_url_first_segment(const ta_url_record *url, uint32_t storage[2])
{
    uint32_t end = 1;
    while (end < url->path.length && url->path.data[end] != '/') ++end;
    if (url->path.length == 0 || end != 3) return (ta_url_span){storage, 0};
    storage[0] = url->path.data[1];
    storage[1] = url->path.data[2];
    return (ta_url_span){storage, 2};
}

static uint32_t ta_url_segments(const ta_url_record *url)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < url->path.length; ++i) count += url->path.data[i] == '/';
    return count;
}

/* Shorten a URL's path (URL standard 4.1): its last segment removed, but a file URL's only
 * segment when it is a normalized Windows drive letter. */
static void ta_url_shorten(ta_url_record *url)
{
    uint32_t storage[3];
    if (ta_equal(ta_url_bytes(&url->scheme), ta_text("file")) && ta_url_segments(url) == 1 &&
        ta_url_drive(ta_url_first_segment(url, storage), true)) return;
    while (url->path.length && url->path.data[url->path.length - 1] != '/') --url->path.length;
    if (url->path.length) --url->path.length;
}

static bool ta_url_push_segment(ta_url_context *context, ta_url_record *url, ta_bytes segment)
{
    return ta_url_put(context, &url->path, '/') && ta_url_append(context, &url->path, segment);
}

static bool ta_url_copy(ta_url_context *context, ta_url_text *to, const ta_url_text *from)
{
    to->length = 0;
    return ta_url_append(context, to, ta_url_bytes(from));
}

/* A path segment that is . or .. with its dots possibly percent-encoded. */
static unsigned ta_url_dots(const ta_url_text *buffer)
{
    ta_bytes text = ta_url_bytes(buffer);
    unsigned dots = 0;
    for (size_t i = 0; i < text.length;) {
        if (text.data[i] == '.') ++i;
        else if (i + 3 <= text.length && text.data[i] == '%' && text.data[i + 1] == '2' && (text.data[i + 2] | 0x20) == 'e') i += 3;
        else return 0;
        if (++dots > 2) return 0;
    }
    return dots;
}

/* The parser's working state beside the record. */
typedef struct {
    ta_url_context *context;
    const ta_url_input *in;
    ta_url_record *url;
    ta_url_points buffer;
    ta_url_text segment;
    bool at_sign, inside_brackets, password_token;
} ta_url_parser;

static int ta_url_take_host(ta_url_parser *parser, bool special)
{
    ta_url_text host = {0};
    int result = ta_url_host(parser->context, &host, (ta_url_host_input){{parser->buffer.data, parser->buffer.length}, special});
    if (result != TA_URL_OK) return result;
    parser->url->host = host;
    parser->url->has_host = true;
    parser->buffer.length = 0;
    return TA_URL_OK;
}

/* One step of the state machine at the pointer: TA_URL_OK to go on, a failure, an error, or
 * TA_URL_STOP when a setter's override ends the parse. */
enum { TA_URL_STOP = 3 };

typedef struct {
    enum ta_url_state state;
    uint32_t pointer;
} ta_url_step;

static int ta_url_parse_step(ta_url_parser *parser, ta_url_step *step)
{
    ta_url_context *context = parser->context;
    ta_url_record *url = parser->url;
    const ta_url_record *base = parser->in->base;
    ta_url_span input = parser->in->input;
    enum ta_url_state override = parser->in->override;
    int32_t c = ta_url_at(input, step->pointer);
    bool special = ta_url_special(url);
    switch (step->state) {
        case TA_URL_SCHEME_START:
            if (ta_url_alpha(c)) {
                if (!ta_url_point(context, &parser->buffer, ta_url_lower((uint32_t)c))) return TA_URL_ERROR;
                step->state = TA_URL_SCHEME;
            } else if (!override) {
                step->state = TA_URL_NO_SCHEME;
                --step->pointer;
            } else return TA_URL_FAILURE;
            return TA_URL_OK;
        case TA_URL_SCHEME:
            if (ta_url_alpha(c) || ta_url_digit(c) || c == '+' || c == '-' || c == '.') {
                if (!ta_url_point(context, &parser->buffer, ta_url_lower((uint32_t)c))) return TA_URL_ERROR;
                return TA_URL_OK;
            }
            if (c == ':') {
                ta_url_text scheme = {0};
                for (uint32_t i = 0; i < parser->buffer.length; ++i)
                    if (!ta_url_put(context, &scheme, parser->buffer.data[i])) return TA_URL_ERROR;
                bool becomes_special = ta_url_default_port(ta_url_bytes(&scheme)) != -2;
                if (override) {
                    if (special != becomes_special) return TA_URL_STOP;
                    if ((url->username.length || url->password.length || url->port >= 0) && ta_equal(ta_url_bytes(&scheme), ta_text("file")))
                        return TA_URL_STOP;
                    if (ta_equal(ta_url_bytes(&url->scheme), ta_text("file")) && url->has_host && url->host.length == 0) return TA_URL_STOP;
                }
                url->scheme = scheme;
                if (override) {
                    if (url->port == ta_url_default_port(ta_url_bytes(&scheme))) url->port = -1;
                    return TA_URL_STOP;
                }
                parser->buffer.length = 0;
                if (ta_equal(ta_url_bytes(&scheme), ta_text("file"))) step->state = TA_URL_FILE;
                else if (becomes_special && base && ta_equal(ta_url_bytes(&base->scheme), ta_url_bytes(&scheme)))
                    step->state = TA_URL_SPECIAL_RELATIVE_OR_AUTHORITY;
                else if (becomes_special) step->state = TA_URL_SPECIAL_AUTHORITY_SLASHES;
                else if (ta_url_at(input, step->pointer + 1) == '/') {
                    step->state = TA_URL_PATH_OR_AUTHORITY;
                    ++step->pointer;
                } else {
                    url->opaque = true;
                    url->path.length = 0;
                    step->state = TA_URL_OPAQUE_PATH;
                }
                return TA_URL_OK;
            }
            if (override) return TA_URL_FAILURE;
            parser->buffer.length = 0;
            step->state = TA_URL_NO_SCHEME;
            step->pointer = (uint32_t)-1;
            return TA_URL_OK;
        case TA_URL_NO_SCHEME:
            if (!base || (base->opaque && c != '#')) return TA_URL_FAILURE;
            if (base->opaque) {
                if (!ta_url_copy(context, &url->scheme, &base->scheme) || !ta_url_copy(context, &url->path, &base->path) ||
                    !ta_url_copy(context, &url->query, &base->query)) return TA_URL_ERROR;
                url->opaque = true;
                url->has_query = base->has_query;
                url->has_fragment = true;
                url->fragment.length = 0;
                step->state = TA_URL_FRAGMENT;
            } else {
                step->state = ta_equal(ta_url_bytes(&base->scheme), ta_text("file")) ? TA_URL_FILE : TA_URL_RELATIVE;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_SPECIAL_RELATIVE_OR_AUTHORITY:
            if (c == '/' && ta_url_at(input, step->pointer + 1) == '/') {
                step->state = TA_URL_SPECIAL_AUTHORITY_IGNORE_SLASHES;
                ++step->pointer;
            } else {
                step->state = TA_URL_RELATIVE;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_PATH_OR_AUTHORITY:
            if (c == '/') step->state = TA_URL_AUTHORITY;
            else {
                step->state = TA_URL_PATH;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_RELATIVE:
            if (!ta_url_copy(context, &url->scheme, &base->scheme)) return TA_URL_ERROR;
            special = ta_url_special(url);
            if (c == '/' || (special && c == '\\')) {
                step->state = TA_URL_RELATIVE_SLASH;
                return TA_URL_OK;
            }
            if (!ta_url_copy(context, &url->username, &base->username) || !ta_url_copy(context, &url->password, &base->password) ||
                !ta_url_copy(context, &url->host, &base->host) || !ta_url_copy(context, &url->path, &base->path) ||
                !ta_url_copy(context, &url->query, &base->query)) return TA_URL_ERROR;
            url->has_host = base->has_host;
            url->port = base->port;
            url->has_query = base->has_query;
            if (c == '?') {
                url->query.length = 0;
                url->has_query = true;
                step->state = TA_URL_QUERY;
            } else if (c == '#') {
                url->fragment.length = 0;
                url->has_fragment = true;
                step->state = TA_URL_FRAGMENT;
            } else if (c != ta_url_eof) {
                url->has_query = false;
                url->query.length = 0;
                ta_url_shorten(url);
                step->state = TA_URL_PATH;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_RELATIVE_SLASH:
            if (special && (c == '/' || c == '\\')) step->state = TA_URL_SPECIAL_AUTHORITY_IGNORE_SLASHES;
            else if (c == '/') step->state = TA_URL_AUTHORITY;
            else {
                if (!ta_url_copy(context, &url->username, &base->username) || !ta_url_copy(context, &url->password, &base->password) ||
                    !ta_url_copy(context, &url->host, &base->host)) return TA_URL_ERROR;
                url->has_host = base->has_host;
                url->port = base->port;
                step->state = TA_URL_PATH;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_SPECIAL_AUTHORITY_SLASHES:
            if (c == '/' && ta_url_at(input, step->pointer + 1) == '/') ++step->pointer;
            else --step->pointer;
            step->state = TA_URL_SPECIAL_AUTHORITY_IGNORE_SLASHES;
            return TA_URL_OK;
        case TA_URL_SPECIAL_AUTHORITY_IGNORE_SLASHES:
            if (c != '/' && c != '\\') {
                step->state = TA_URL_AUTHORITY;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_AUTHORITY:
            if (c == '@') {
                if (parser->at_sign) {
                    ta_url_text *into = parser->password_token ? &url->password : &url->username;
                    if (!ta_url_append(context, into, ta_text("%40"))) return TA_URL_ERROR;
                }
                parser->at_sign = true;
                for (uint32_t i = 0; i < parser->buffer.length; ++i) {
                    uint32_t point = parser->buffer.data[i];
                    if (point == ':' && !parser->password_token) {
                        parser->password_token = true;
                        continue;
                    }
                    ta_url_text *into = parser->password_token ? &url->password : &url->username;
                    if (!ta_url_encode(context, into, (ta_url_encoding){point, TA_URL_USERINFO_SET})) return TA_URL_ERROR;
                }
                parser->buffer.length = 0;
            } else if (c == ta_url_eof || c == '/' || c == '?' || c == '#' || (special && c == '\\')) {
                if (parser->at_sign && parser->buffer.length == 0) return TA_URL_FAILURE;
                step->pointer -= parser->buffer.length + 1;
                parser->buffer.length = 0;
                step->state = TA_URL_HOST;
            } else if (!ta_url_point(context, &parser->buffer, (uint32_t)c)) return TA_URL_ERROR;
            return TA_URL_OK;
        case TA_URL_HOST:
        case TA_URL_HOSTNAME:
            if (override && ta_equal(ta_url_bytes(&url->scheme), ta_text("file"))) {
                --step->pointer;
                step->state = TA_URL_FILE_HOST;
            } else if (c == ':' && !parser->inside_brackets) {
                if (parser->buffer.length == 0) return TA_URL_FAILURE;
                if (override == TA_URL_HOSTNAME) return TA_URL_STOP;
                int result = ta_url_take_host(parser, special);
                if (result != TA_URL_OK) return result;
                step->state = TA_URL_PORT;
            } else if (c == ta_url_eof || c == '/' || c == '?' || c == '#' || (special && c == '\\')) {
                --step->pointer;
                if (special && parser->buffer.length == 0) return TA_URL_FAILURE;
                if (override && parser->buffer.length == 0 && (url->username.length || url->password.length || url->port >= 0))
                    return TA_URL_STOP;
                int result = ta_url_take_host(parser, special);
                if (result != TA_URL_OK) return result;
                step->state = TA_URL_PATH_START;
                if (override) return TA_URL_STOP;
            } else {
                if (c == '[') parser->inside_brackets = true;
                if (c == ']') parser->inside_brackets = false;
                if (!ta_url_point(context, &parser->buffer, (uint32_t)c)) return TA_URL_ERROR;
            }
            return TA_URL_OK;
        case TA_URL_PORT:
            if (ta_url_digit(c)) {
                if (!ta_url_point(context, &parser->buffer, (uint32_t)c)) return TA_URL_ERROR;
                return TA_URL_OK;
            }
            if (c == ta_url_eof || c == '/' || c == '?' || c == '#' || (special && c == '\\') || override) {
                if (parser->buffer.length) {
                    double port = 0;
                    for (uint32_t i = 0; i < parser->buffer.length && port <= 65535; ++i) port = port * 10 + (parser->buffer.data[i] - '0');
                    if (port > 65535) return TA_URL_FAILURE;
                    url->port = (int32_t)port == ta_url_default_port(ta_url_bytes(&url->scheme)) ? -1 : (int32_t)port;
                    parser->buffer.length = 0;
                }
                if (override) return TA_URL_STOP;
                step->state = TA_URL_PATH_START;
                --step->pointer;
                return TA_URL_OK;
            }
            return TA_URL_FAILURE;
        case TA_URL_FILE:
            url->scheme.length = 0;
            if (!ta_url_append(context, &url->scheme, ta_text("file"))) return TA_URL_ERROR;
            url->has_host = true;
            url->host.length = 0;
            if (c == '/' || c == '\\') step->state = TA_URL_FILE_SLASH;
            else if (base && ta_equal(ta_url_bytes(&base->scheme), ta_text("file"))) {
                if (!ta_url_copy(context, &url->host, &base->host) || !ta_url_copy(context, &url->path, &base->path) ||
                    !ta_url_copy(context, &url->query, &base->query)) return TA_URL_ERROR;
                url->has_host = base->has_host;
                url->has_query = base->has_query;
                if (c == '?') {
                    url->query.length = 0;
                    url->has_query = true;
                    step->state = TA_URL_QUERY;
                } else if (c == '#') {
                    url->fragment.length = 0;
                    url->has_fragment = true;
                    step->state = TA_URL_FRAGMENT;
                } else if (c != ta_url_eof) {
                    url->has_query = false;
                    url->query.length = 0;
                    if (!ta_url_starts_with_drive(input, step->pointer)) ta_url_shorten(url);
                    else url->path.length = 0;
                    step->state = TA_URL_PATH;
                    --step->pointer;
                }
            } else {
                step->state = TA_URL_PATH;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_FILE_SLASH:
            if (c == '/' || c == '\\') step->state = TA_URL_FILE_HOST;
            else {
                if (base && ta_equal(ta_url_bytes(&base->scheme), ta_text("file"))) {
                    if (!ta_url_copy(context, &url->host, &base->host)) return TA_URL_ERROR;
                    url->has_host = base->has_host;
                    uint32_t storage[3];
                    ta_url_span first = ta_url_first_segment(base, storage);
                    if (!ta_url_starts_with_drive(input, step->pointer) && ta_url_segments(base) >= 1 && ta_url_drive(first, true)) {
                        uint8_t drive[2] = {(uint8_t)first.data[0], (uint8_t)first.data[1]};
                        if (!ta_url_push_segment(context, url, (ta_bytes){drive, 2})) return TA_URL_ERROR;
                    }
                }
                step->state = TA_URL_PATH;
                --step->pointer;
            }
            return TA_URL_OK;
        case TA_URL_FILE_HOST:
            if (c == ta_url_eof || c == '/' || c == '\\' || c == '?' || c == '#') {
                --step->pointer;
                if (!override && ta_url_drive((ta_url_span){parser->buffer.data, parser->buffer.length}, false))
                    step->state = TA_URL_PATH; /* The buffer is kept: the path state takes it. */
                else if (parser->buffer.length == 0) {
                    url->has_host = true;
                    url->host.length = 0;
                    if (override) return TA_URL_STOP;
                    step->state = TA_URL_PATH_START;
                } else {
                    int result = ta_url_take_host(parser, true);
                    if (result != TA_URL_OK) return result;
                    if (ta_equal(ta_url_bytes(&url->host), ta_text("localhost"))) url->host.length = 0;
                    if (override) return TA_URL_STOP;
                    step->state = TA_URL_PATH_START;
                }
            } else if (!ta_url_point(context, &parser->buffer, (uint32_t)c)) return TA_URL_ERROR;
            return TA_URL_OK;
        case TA_URL_PATH_START:
            if (special) {
                step->state = TA_URL_PATH;
                if (c != '/' && c != '\\') --step->pointer;
            } else if (!override && c == '?') {
                url->query.length = 0;
                url->has_query = true;
                step->state = TA_URL_QUERY;
            } else if (!override && c == '#') {
                url->fragment.length = 0;
                url->has_fragment = true;
                step->state = TA_URL_FRAGMENT;
            } else if (c != ta_url_eof) {
                step->state = TA_URL_PATH;
                if (c != '/') --step->pointer;
            } else if (override && !url->has_host && !ta_url_push_segment(context, url, ta_text(""))) return TA_URL_ERROR;
            return TA_URL_OK;
        case TA_URL_PATH: {
            bool slash = c == '/' || (special && c == '\\');
            if (c == ta_url_eof || slash || (!override && (c == '?' || c == '#'))) {
                /* A buffer the file host state left holds a drive letter's two points, unencoded. */
                if (parser->buffer.length) {
                    for (uint32_t i = 0; i < parser->buffer.length; ++i)
                        if (!ta_url_encode(context, &parser->segment, (ta_url_encoding){parser->buffer.data[i], TA_URL_PATH_SET})) return TA_URL_ERROR;
                    parser->buffer.length = 0;
                }
                unsigned dots = ta_url_dots(&parser->segment);
                if (dots == 2) {
                    ta_url_shorten(url);
                    if (!slash && !ta_url_push_segment(context, url, ta_text(""))) return TA_URL_ERROR;
                } else if (dots == 1) {
                    if (!slash && !ta_url_push_segment(context, url, ta_text(""))) return TA_URL_ERROR;
                } else {
                    ta_url_span segment_span = {0};
                    uint32_t drive[2];
                    if (parser->segment.length == 2) {
                        drive[0] = parser->segment.data[0];
                        drive[1] = parser->segment.data[1];
                        segment_span = (ta_url_span){drive, 2};
                    }
                    if (ta_equal(ta_url_bytes(&url->scheme), ta_text("file")) && url->path.length == 0 && ta_url_drive(segment_span, false))
                        parser->segment.data[1] = ':';
                    if (!ta_url_push_segment(context, url, ta_url_bytes(&parser->segment))) return TA_URL_ERROR;
                }
                parser->segment.length = 0;
                if (c == '?') {
                    url->query.length = 0;
                    url->has_query = true;
                    step->state = TA_URL_QUERY;
                }
                if (c == '#') {
                    url->fragment.length = 0;
                    url->has_fragment = true;
                    step->state = TA_URL_FRAGMENT;
                }
            } else if (!ta_url_encode(context, &parser->segment, (ta_url_encoding){(uint32_t)c, TA_URL_PATH_SET})) return TA_URL_ERROR;
            return TA_URL_OK;
        }
        case TA_URL_OPAQUE_PATH:
            if (c == '?') {
                url->query.length = 0;
                url->has_query = true;
                step->state = TA_URL_QUERY;
            } else if (c == '#') {
                url->fragment.length = 0;
                url->has_fragment = true;
                step->state = TA_URL_FRAGMENT;
            } else if (c == ' ') {
                int32_t next = ta_url_at(input, step->pointer + 1);
                if (!ta_url_append(context, &url->path, next == '?' || next == '#' ? ta_text("%20") : ta_text(" "))) return TA_URL_ERROR;
            } else if (c != ta_url_eof && !ta_url_encode(context, &url->path, (ta_url_encoding){(uint32_t)c, TA_URL_C0_CONTROL}))
                return TA_URL_ERROR;
            return TA_URL_OK;
        case TA_URL_QUERY:
            if ((!override && c == '#') || c == ta_url_eof) {
                enum ta_url_encode_set set = special ? TA_URL_SPECIAL_QUERY_SET : TA_URL_QUERY_SET;
                for (uint32_t i = 0; i < parser->buffer.length; ++i)
                    if (!ta_url_encode(context, &url->query, (ta_url_encoding){parser->buffer.data[i], set})) return TA_URL_ERROR;
                parser->buffer.length = 0;
                if (c == '#') {
                    url->fragment.length = 0;
                    url->has_fragment = true;
                    step->state = TA_URL_FRAGMENT;
                }
            } else if (!ta_url_point(context, &parser->buffer, (uint32_t)c)) return TA_URL_ERROR;
            return TA_URL_OK;
        case TA_URL_FRAGMENT:
            if (c != ta_url_eof && !ta_url_encode(context, &url->fragment, (ta_url_encoding){(uint32_t)c, TA_URL_FRAGMENT_SET}))
                return TA_URL_ERROR;
            return TA_URL_OK;
        default: return TA_URL_FAILURE;
    }
}

/* The basic URL parser over the input into url: a new record, or, with a state override, the
 * record a setter changes. */
static int ta_url_parse(ta_url_context *context, const ta_url_input *in, ta_url_record *url)
{
    ta_url_parser parser = {.context = context, .in = in, .url = url};
    ta_url_step step = {in->override ? in->override : TA_URL_SCHEME_START, 0};
    if (!in->override) *url = (ta_url_record){.port = -1};
    for (;; ++step.pointer) {
        int result = ta_url_parse_step(&parser, &step);
        if (result == TA_URL_STOP) return TA_URL_OK;
        if (result != TA_URL_OK) return result;
        if (step.pointer != (uint32_t)-1 && step.pointer >= in->input.length) break;
    }
    return TA_URL_OK;
}

/* The input as the parser reads it (URL standard 4.4, steps 1 to 3): the string's units as code
 * points, a lone surrogate as U+FFFD; leading and trailing C0 controls and spaces stripped
 * unless trim is false; ASCII tabs and newlines removed. */
typedef struct {
    ta_bytes units;
    bool trim;
} ta_url_source;

static bool ta_url_points_of(ta_url_context *context, ta_url_source source, ta_url_span *span)
{
    size_t count = source.units.length / 2;
    uint32_t *points = ta_allocate(ta_heap_arena(context->state), (count ? count : 1) * sizeof *points, _Alignof(uint32_t));
    if (!points) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
    uint32_t length = 0;
    for (size_t at = 0; at < count;) points[length++] = ta_url_next_point(source.units, &at);
    uint32_t start = 0;
    if (source.trim) {
        while (start < length && points[start] <= 0x20) ++start;
        while (length > start && points[length - 1] <= 0x20) --length;
    }
    uint32_t kept = 0;
    for (uint32_t i = start; i < length; ++i)
        if (points[i] != '\t' && points[i] != '\n' && points[i] != '\r') points[kept++] = points[i];
    *span = (ta_url_span){points, kept};
    return true;
}

/* The URL serializer (URL standard 4.5), without the fragment when exclude is set. */
static bool ta_url_serialize(ta_url_context *context, const ta_url_record *url, ta_url_text *out)
{
    out->length = 0;
    if (!ta_url_append(context, out, ta_url_bytes(&url->scheme)) || !ta_url_put(context, out, ':')) return false;
    if (url->has_host) {
        if (!ta_url_append(context, out, ta_text("//"))) return false;
        if (url->username.length || url->password.length) {
            if (!ta_url_append(context, out, ta_url_bytes(&url->username))) return false;
            if (url->password.length && (!ta_url_put(context, out, ':') || !ta_url_append(context, out, ta_url_bytes(&url->password))))
                return false;
            if (!ta_url_put(context, out, '@')) return false;
        }
        if (!ta_url_append(context, out, ta_url_bytes(&url->host))) return false;
        if (url->port >= 0) {
            uint8_t digits[8];
            size_t n = ta_number_ascii(url->port, digits);
            if (!ta_url_put(context, out, ':') || !ta_url_append(context, out, (ta_bytes){digits, n})) return false;
        }
    }
    if (!url->has_host && !url->opaque && ta_url_segments(url) > 1 && url->path.length > 1 && url->path.data[1] == '/' &&
        !ta_url_append(context, out, ta_text("/."))) return false;
    if (!ta_url_append(context, out, ta_url_bytes(&url->path))) return false;
    if (url->has_query && (!ta_url_put(context, out, '?') || !ta_url_append(context, out, ta_url_bytes(&url->query)))) return false;
    if (url->has_fragment && (!ta_url_put(context, out, '#') || !ta_url_append(context, out, ta_url_bytes(&url->fragment)))) return false;
    return true;
}

/* --- URL objects (URL standard 6.1) ---------------------------------------------------------- */

static ta_record *ta_url_branded(const ta_tinyscript_executor *state, ta_binary64 value, uint8_t brand)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == brand ? object->value.ordinary.record : NULL;
}

static ta_url_box *ta_url_at_value(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return (ta_url_box *)ta_url_branded(state, value, TA_BRAND_URL);
}

static ta_params_box *ta_params_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return (ta_params_box *)ta_url_branded(state, value, TA_BRAND_URLSEARCHPARAMS);
}

/* A string value's units, read into the caller's view: a one-unit string's units live in the
 * view itself, so they last as long as it does. */
static bool ta_url_units(ta_tinyscript_executor *state, ta_binary64 value, ta_string_view *view)
{
    return ta_string_view_at(state, ta_unpack_scalar(value), view) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* A WebIDL USVString argument's units: ToString, a Symbol a TypeError (the code points replace
 * lone surrogates when they are read). */
static bool ta_url_argument(ta_tinyscript_executor *state, ta_binary64 argument, ta_string_view *view)
{
    if (ta_tag_kind(argument.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
    if (!ta_value_string(state, argument)) return false;
    return ta_url_units(state, ta_pack_value(TA_STRING, ta_pop(state)), view);
}

/* An ASCII text as a string value, pushed. */
static bool ta_url_push_text(ta_tinyscript_executor *state, ta_bytes text)
{
    return ta_ascii_value(state, text);
}

/* The record a URL object's serialization parses to. */
static int ta_url_record_of(ta_url_context *context, const ta_url_box *box, ta_url_record *url)
{
    ta_string_view text;
    ta_url_span span;
    if (!ta_url_units(context->state, box->href, &text) || !ta_url_points_of(context, (ta_url_source){text.units, false}, &span))
        return TA_URL_ERROR;
    int result = ta_url_parse(context, &(ta_url_input){span, NULL, TA_URL_NO_OVERRIDE}, url);
    return result == TA_URL_FAILURE ? (ta_runtime_error(context->state, TA_TINYSCRIPT_TRAP), TA_URL_ERROR) : result;
}

/* A URL object's serialization replaced by the record's. */
static bool ta_url_store(ta_url_context *context, ta_url_box *box, const ta_url_record *url)
{
    ta_url_text href = {0};
    if (!ta_url_serialize(context, url, &href) || !ta_url_push_text(context->state, ta_url_bytes(&href))) return false;
    box->href = ta_pop_slot(context->state);
    return true;
}

/* The parse of a URL string against an optional base string (the API URL parser, URL standard
 * 6.1): TA_URL_FAILURE when either fails. */
typedef struct {
    ta_binary64 url, base;
    bool has_base;
} ta_url_arguments;

static int ta_url_parse_arguments(ta_url_context *context, const ta_url_arguments *arguments, ta_url_record *url)
{
    ta_tinyscript_executor *state = context->state;
    ta_url_record base;
    ta_string_view text;
    ta_url_span span;
    if (arguments->has_base) {
        if (!ta_url_argument(state, arguments->base, &text) || !ta_url_points_of(context, (ta_url_source){text.units, true}, &span))
            return TA_URL_ERROR;
        int result = ta_url_parse(context, &(ta_url_input){span, NULL, TA_URL_NO_OVERRIDE}, &base);
        if (result != TA_URL_OK) return result;
    }
    if (!ta_url_argument(state, arguments->url, &text) || !ta_url_points_of(context, (ta_url_source){text.units, true}, &span))
        return TA_URL_ERROR;
    return ta_url_parse(context, &(ta_url_input){span, arguments->has_base ? &base : NULL, TA_URL_NO_OVERRIDE}, url);
}

static ta_url_arguments ta_url_arguments_of(ta_native_arguments args)
{
    ta_binary64 base = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    return (ta_url_arguments){args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), base, ta_tag_kind(base.bits) != TA_VOID};
}

/* A new URL object of the record with the prototype, pushed. */
static bool ta_url_object(ta_url_context *context, const ta_url_record *url, ta_binary64 prototype)
{
    ta_tinyscript_executor *state = context->state;
    ta_url_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_url_box));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_url_box){.ordinary = {.prototype = prototype, .indices = TA_INDICES_NONE}, .href = ta_pack_value(TA_VOID, 0),
        .params = ta_pack_value(TA_VOID, 0)};
    if (!ta_url_store(context, box, url)) return false;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_URL}}))
        return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* --- application/x-www-form-urlencoded (URL standard 5) -------------------------------------- */

/* A name and a value, as UTF-16 units. */
typedef struct {
    ta_bytes name, value;
} ta_url_pair;

/* A URLSearchParams list. */
typedef struct {
    ta_url_pair *pairs;
    uint32_t count, capacity;
} ta_url_list;

static bool ta_url_list_add(ta_url_context *context, ta_url_list *list, ta_url_pair pair)
{
    if (list->count == list->capacity) {
        uint32_t capacity = list->capacity ? 2 * list->capacity : 8;
        ta_url_pair *pairs = ta_allocate(ta_heap_arena(context->state), (size_t)capacity * sizeof *pairs, _Alignof(ta_url_pair));
        if (!pairs) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
        if (list->count) ta_copy(pairs, list->pairs, (size_t)list->count * sizeof *pairs);
        list->pairs = pairs;
        list->capacity = capacity;
    }
    list->pairs[list->count++] = pair;
    return true;
}

/* UTF-8 decode without BOM (Encoding 4.1, the UTF-8 decoder): the bytes as UTF-16 units, each
 * maximal subpart of an ill-formed sequence one U+FFFD. */
static bool ta_url_utf8_units(ta_url_context *context, ta_bytes bytes, ta_bytes *units)
{
    uint8_t *out = ta_allocate(ta_heap_arena(context->state), bytes.length * 2 + 2, 1);
    if (!out) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
    size_t written = 0;
    for (size_t i = 0; i < bytes.length;) {
        uint32_t byte = bytes.data[i], code_point = 0xFFFD;
        size_t needed = byte >= 0xF0 && byte <= 0xF4 ? 3 : byte >= 0xE0 && byte <= 0xEF ? 2 : byte >= 0xC2 && byte <= 0xDF ? 1 : 0;
        uint32_t lower = byte == 0xE0 ? 0xA0 : byte == 0xF0 ? 0x90 : 0x80, upper = byte == 0xED ? 0x9F : byte == 0xF4 ? 0x8F : 0xBF;
        ++i;
        if (byte < 0x80) code_point = byte;
        else if (needed) {
            uint32_t value = byte & (0x3F >> needed);
            size_t seen = 0;
            while (seen < needed && i < bytes.length && bytes.data[i] >= (seen ? 0x80 : lower) && bytes.data[i] <= (seen ? 0xBF : upper)) {
                value = value << 6 | (bytes.data[i] & 0x3F);
                ++i;
                ++seen;
            }
            if (seen == needed) code_point = value;
        }
        if (code_point >= 0x10000) {
            uint32_t lead = 0xD800 + ((code_point - 0x10000) >> 10), trail = 0xDC00 + ((code_point - 0x10000) & 0x3FF);
            out[written++] = (uint8_t)lead;
            out[written++] = (uint8_t)(lead >> 8);
            code_point = trail;
        }
        out[written++] = (uint8_t)code_point;
        out[written++] = (uint8_t)(code_point >> 8);
    }
    *units = (ta_bytes){out, written};
    return true;
}

/* A name or a value of the form: + as a space, then percent-decoded, then UTF-8 decoded. */
static bool ta_url_form_text(ta_url_context *context, ta_bytes bytes, ta_bytes *units)
{
    uint8_t *decoded = ta_allocate(ta_heap_arena(context->state), bytes.length + 1, 1);
    if (!decoded) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
    size_t length = 0;
    for (size_t i = 0; i < bytes.length; ++i) {
        uint8_t byte = bytes.data[i];
        if (byte == '+') byte = ' ';
        else if (byte == '%' && i + 2 < bytes.length && ta_url_hex(bytes.data[i + 1]) &&
                 ta_url_hex(bytes.data[i + 2])) {
            byte = (uint8_t)(ta_url_hex_value(bytes.data[i + 1]) * 16 + ta_url_hex_value(bytes.data[i + 2]));
            i += 2;
        }
        decoded[length++] = byte;
    }
    return ta_url_utf8_units(context, (ta_bytes){decoded, length}, units);
}

/* The application/x-www-form-urlencoded parser (URL standard 5.1) of bytes into a list. */
static bool ta_url_form_parse(ta_url_context *context, ta_bytes bytes, ta_url_list *list)
{
    *list = (ta_url_list){0};
    for (size_t start = 0; start <= bytes.length;) {
        size_t end = start;
        while (end < bytes.length && bytes.data[end] != '&') ++end;
        if (end > start) {
            size_t equals = start;
            while (equals < end && bytes.data[equals] != '=') ++equals;
            ta_url_pair pair;
            if (!ta_url_form_text(context, (ta_bytes){bytes.data + start, equals - start}, &pair.name) ||
                !ta_url_form_text(context, equals < end ? (ta_bytes){bytes.data + equals + 1, end - equals - 1} : (ta_bytes){0}, &pair.value) ||
                !ta_url_list_add(context, list, pair)) return false;
        }
        start = end + 1;
    }
    return true;
}

/* Units as UTF-8 bytes, a lone surrogate as U+FFFD's. */
static bool ta_url_utf8(ta_url_context *context, ta_bytes units, ta_url_text *out)
{
    for (size_t at = 0; at < units.length / 2;) {
        uint8_t bytes[4];
        size_t length = ta_url_utf8_bytes(ta_url_next_point(units, &at), bytes);
        if (!ta_url_append(context, out, (ta_bytes){bytes, length})) return false;
    }
    return true;
}

/* The urlencoded serializer's encoding of a name or a value: the form set, a space as +. */
static bool ta_url_form_encode(ta_url_context *context, ta_bytes units, ta_url_text *out)
{
    ta_url_text bytes = {0};
    if (!ta_url_utf8(context, units, &bytes)) return false;
    static const char hex[] = "0123456789ABCDEF";
    for (uint32_t i = 0; i < bytes.length; ++i) {
        uint8_t byte = bytes.data[i];
        if (byte == ' ') {
            if (!ta_url_put(context, out, '+')) return false;
        } else if (byte >= 0x80 || ta_url_encoded(byte, TA_URL_FORM_SET)) {
            uint8_t escape[3] = {'%', (uint8_t)hex[byte >> 4], (uint8_t)hex[byte & 15]};
            if (!ta_url_append(context, out, (ta_bytes){escape, 3})) return false;
        } else if (!ta_url_put(context, out, byte)) return false;
    }
    return true;
}

/* The application/x-www-form-urlencoded serializer (URL standard 5.2). */
static bool ta_url_form_serialize(ta_url_context *context, const ta_url_list *list, ta_url_text *out)
{
    out->length = 0;
    for (uint32_t i = 0; i < list->count; ++i) {
        if ((i && !ta_url_put(context, out, '&')) || !ta_url_form_encode(context, list->pairs[i].name, out) ||
            !ta_url_put(context, out, '=') || !ta_url_form_encode(context, list->pairs[i].value, out)) return false;
    }
    return true;
}

/* The list of a URLSearchParams: its URL's query parsed, or its own. */
static bool ta_params_list(ta_url_context *context, const ta_params_box *params, ta_url_list *list)
{
    ta_tinyscript_executor *state = context->state;
    if (ta_tag_kind(params->url.bits) != TA_VOID) {
        ta_url_record url;
        int result = ta_url_record_of(context, ta_url_at_value(state, params->url), &url);
        if (result != TA_URL_OK) return false;
        if (!url.has_query) {
            *list = (ta_url_list){0};
            return true;
        }
        return ta_url_form_parse(context, ta_url_bytes(&url.query), list);
    }
    *list = (ta_url_list){0};
    ta_string_view text;
    if (!ta_url_units(state, params->list, &text)) return false;
    ta_bytes blob = text.units;
    for (size_t at = 0; at + 4 <= blob.length;) {
        ta_url_pair pair;
        ta_bytes *parts[2] = {&pair.name, &pair.value};
        for (int part = 0; part < 2; ++part) {
            size_t length = ((size_t)blob.data[at] | (size_t)blob.data[at + 1] << 8 | (size_t)blob.data[at + 2] << 16 |
                (size_t)blob.data[at + 3] << 24) * 2;
            at += 4;
            *parts[part] = (ta_bytes){blob.data + at, length};
            at += length;
        }
        if (!ta_url_list_add(context, list, pair)) return false;
    }
    return true;
}

/* The update steps (URL standard 6.2): a URL's query set to the list serialized (null when it is
 * empty), else the list kept as the URLSearchParams's own. */
static bool ta_params_update(ta_url_context *context, ta_params_box *params, const ta_url_list *list)
{
    ta_tinyscript_executor *state = context->state;
    if (ta_tag_kind(params->url.bits) != TA_VOID) {
        ta_url_box *box = ta_url_at_value(state, params->url);
        ta_url_record url;
        if (ta_url_record_of(context, box, &url) != TA_URL_OK) return false;
        ta_url_text query = {0};
        if (!ta_url_form_serialize(context, list, &query)) return false;
        url.query = query;
        url.has_query = query.length != 0;
        return ta_url_store(context, box, &url);
    }
    size_t units = 0;
    for (uint32_t i = 0; i < list->count; ++i) units += 4 + list->pairs[i].name.length / 2 + list->pairs[i].value.length / 2;
    ta_buffer *storage = ta_new_units(state, units);
    if (!storage) return false;
    size_t at = 0;
    for (uint32_t i = 0; i < list->count; ++i) {
        const ta_bytes parts[2] = {list->pairs[i].name, list->pairs[i].value};
        for (int part = 0; part < 2; ++part) {
            size_t length = parts[part].length / 2;
            for (int shift = 0; shift < 32; shift += 8) storage->data[at++] = (uint8_t)(length >> shift);
            if (parts[part].length) ta_copy(storage->data + at, parts[part].data, parts[part].length);
            at += parts[part].length;
        }
    }
    if (!ta_finish_units(state, storage)) return false;
    params->list = ta_pop_slot(state);
    return true;
}

/* --- URL's getters and setters (URL standard 6.1) -------------------------------------------- */

static bool ta_url_push_port(ta_tinyscript_executor *state, int32_t port)
{
    uint8_t digits[8];
    size_t n = port >= 0 ? ta_number_ascii(port, digits) : 0;
    return ta_url_push_text(state, (ta_bytes){digits, n});
}

/* The serialization of a URL's origin (HTML's origin of a URL): scheme://host[:port] for a
 * special scheme but file, the origin of the URL a blob URL's path names when it is http or https,
 * and null for any other (an opaque origin). */
static bool ta_url_origin(ta_url_context *context, const ta_url_record *url, ta_url_text *out)
{
    ta_bytes scheme = ta_url_bytes(&url->scheme);
    if (ta_equal(scheme, ta_text("blob"))) {
        ta_url_record inner;
        ta_url_span span;
        ta_buffer *units = ta_new_units(context->state, url->path.length);
        if (!units) return false;
        for (uint32_t i = 0; i < url->path.length; ++i) {
            units->data[2 * i] = url->path.data[i];
            units->data[2 * i + 1] = 0;
        }
        if (!ta_url_points_of(context, (ta_url_source){{units->data, units->length}, true}, &span)) return false;
        int result = ta_url_parse(context, &(ta_url_input){span, NULL, TA_URL_NO_OVERRIDE}, &inner);
        if (result == TA_URL_ERROR) return false;
        if (result == TA_URL_OK && (ta_equal(ta_url_bytes(&inner.scheme), ta_text("http")) || ta_equal(ta_url_bytes(&inner.scheme), ta_text("https"))))
            return ta_url_origin(context, &inner, out);
        return ta_url_append(context, out, ta_text("null"));
    }
    int32_t port = ta_url_default_port(scheme);
    if (port == -2 || ta_equal(scheme, ta_text("file"))) return ta_url_append(context, out, ta_text("null"));
    if (!ta_url_append(context, out, scheme) || !ta_url_append(context, out, ta_text("://")) || !ta_url_append(context, out, ta_url_bytes(&url->host)))
        return false;
    if (url->port < 0) return true;
    uint8_t digits[8];
    size_t n = ta_number_ascii(url->port, digits);
    return ta_url_put(context, out, ':') && ta_url_append(context, out, (ta_bytes){digits, n});
}

/* A URL getter's value, pushed. */
static bool ta_url_get(ta_url_context *context, uint32_t id, const ta_url_record *url)
{
    ta_tinyscript_executor *state = context->state;
    ta_url_text text = {0};
    switch (id) {
        case TA_NATIVE_GET_URL_ORIGIN:
            return ta_url_origin(context, url, &text) && ta_url_push_text(state, ta_url_bytes(&text));
        case TA_NATIVE_GET_URL_PROTOCOL:
            return ta_url_append(context, &text, ta_url_bytes(&url->scheme)) && ta_url_put(context, &text, ':') &&
                ta_url_push_text(state, ta_url_bytes(&text));
        case TA_NATIVE_GET_URL_USERNAME: return ta_url_push_text(state, ta_url_bytes(&url->username));
        case TA_NATIVE_GET_URL_PASSWORD: return ta_url_push_text(state, ta_url_bytes(&url->password));
        case TA_NATIVE_GET_URL_HOST:
            if (!ta_url_append(context, &text, ta_url_bytes(&url->host))) return false;
            if (url->port >= 0) {
                uint8_t digits[8];
                size_t n = ta_number_ascii(url->port, digits);
                if (!ta_url_put(context, &text, ':') || !ta_url_append(context, &text, (ta_bytes){digits, n})) return false;
            }
            return ta_url_push_text(state, ta_url_bytes(&text));
        case TA_NATIVE_GET_URL_HOSTNAME: return ta_url_push_text(state, ta_url_bytes(&url->host));
        case TA_NATIVE_GET_URL_PORT: return ta_url_push_port(state, url->port);
        case TA_NATIVE_GET_URL_PATHNAME: return ta_url_push_text(state, ta_url_bytes(&url->path));
        case TA_NATIVE_GET_URL_SEARCH:
        case TA_NATIVE_GET_URL_HASH: {
            bool search = id == TA_NATIVE_GET_URL_SEARCH;
            const ta_url_text *part = search ? &url->query : &url->fragment;
            if (!part->length) return ta_url_push_text(state, ta_text(""));
            return ta_url_put(context, &text, search ? '?' : '#') && ta_url_append(context, &text, ta_url_bytes(part)) &&
                ta_url_push_text(state, ta_url_bytes(&text));
        }
        default: {
            ta_url_text href = {0};
            return ta_url_serialize(context, url, &href) && ta_url_push_text(state, ta_url_bytes(&href));
        }
    }
}

/* Whether a URL cannot have a username, password or port: no host, the empty host, or file. */
static bool ta_url_no_credentials(const ta_url_record *url)
{
    return !url->has_host || url->host.length == 0 || ta_equal(ta_url_bytes(&url->scheme), ta_text("file"));
}

/* A setter's input as the parser reads it with a state override: not trimmed. */
static bool ta_url_setter_input(ta_url_context *context, ta_bytes units, ta_url_span *span)
{
    return ta_url_points_of(context, (ta_url_source){units, false}, span);
}

/* A run of the basic parser with a state override over the record, in place: a failure keeps what
 * the run changed before it (example.com:65536 sets the host), and the setter drops the failure. */
typedef struct {
    ta_url_span input;
    enum ta_url_state override;
} ta_url_override;

static int ta_url_override_parse(ta_url_context *context, ta_url_record *url, ta_url_override run)
{
    return ta_url_parse(context, &(ta_url_input){run.input, NULL, run.override}, url) == TA_URL_ERROR ? TA_URL_ERROR : TA_URL_OK;
}

/* A URL setter (URL standard 6.1): the record changed, true when it changed or stayed. */
typedef struct {
    uint32_t id;
    ta_bytes value;
} ta_url_setter;

static bool ta_url_set(ta_url_context *context, ta_url_record *url, ta_url_setter setter)
{
    ta_url_span span;
    if (!ta_url_setter_input(context, setter.value, &span)) return false;
    switch (setter.id) {
        case TA_NATIVE_SET_URL_PROTOCOL: {
            uint32_t *points = ta_allocate(ta_heap_arena(context->state), ((size_t)span.length + 1) * sizeof *points, _Alignof(uint32_t));
            if (!points) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
            if (span.length) ta_copy(points, span.data, (size_t)span.length * sizeof *points);
            points[span.length] = ':';
            return ta_url_override_parse(context, url, (ta_url_override){{points, span.length + 1}, TA_URL_SCHEME_START}) != TA_URL_ERROR;
        }
        case TA_NATIVE_SET_URL_USERNAME:
        case TA_NATIVE_SET_URL_PASSWORD: {
            if (ta_url_no_credentials(url)) return true;
            ta_url_text *into = setter.id == TA_NATIVE_SET_URL_USERNAME ? &url->username : &url->password;
            /* The value itself, tabs and newlines encoded, not removed as the parser removes them. */
            ta_url_text text = {0};
            for (size_t at = 0; at < setter.value.length / 2;)
                if (!ta_url_encode(context, &text, (ta_url_encoding){ta_url_next_point(setter.value, &at), TA_URL_USERINFO_SET})) return false;
            *into = text;
            return true;
        }
        case TA_NATIVE_SET_URL_HOST:
        case TA_NATIVE_SET_URL_HOSTNAME:
            if (url->opaque) return true;
            return ta_url_override_parse(context, url, (ta_url_override){span, setter.id == TA_NATIVE_SET_URL_HOST ? TA_URL_HOST : TA_URL_HOSTNAME}) != TA_URL_ERROR;
        case TA_NATIVE_SET_URL_PORT:
            if (ta_url_no_credentials(url)) return true;
            if (setter.value.length == 0) {
                url->port = -1;
                return true;
            }
            return ta_url_override_parse(context, url, (ta_url_override){span, TA_URL_PORT}) != TA_URL_ERROR;
        case TA_NATIVE_SET_URL_PATHNAME: {
            if (url->opaque) return true;
            ta_url_record copy = *url;
            copy.path = (ta_url_text){0};
            if (ta_url_parse(context, &(ta_url_input){span, NULL, TA_URL_PATH_START}, &copy) == TA_URL_ERROR) return false;
            *url = copy;
            return true;
        }
        case TA_NATIVE_SET_URL_SEARCH:
        case TA_NATIVE_SET_URL_HASH: {
            bool search = setter.id == TA_NATIVE_SET_URL_SEARCH;
            ta_url_record copy = *url;
            if (setter.value.length == 0) {
                if (search) url->has_query = false;
                else url->has_fragment = false;
                return true;
            }
            /* One leading ? or # of the value itself is dropped, before the parser drops tabs. */
            ta_bytes rest = setter.value;
            if (rest.data[1] == 0 && rest.data[0] == (search ? '?' : '#')) rest = (ta_bytes){rest.data + 2, rest.length - 2};
            if (!ta_url_setter_input(context, rest, &span)) return false;
            if (search) {
                copy.query = (ta_url_text){0};
                copy.has_query = true;
            } else {
                copy.fragment = (ta_url_text){0};
                copy.has_fragment = true;
            }
            if (ta_url_parse(context, &(ta_url_input){span, NULL, search ? TA_URL_QUERY : TA_URL_FRAGMENT}, &copy) ==
                TA_URL_ERROR) return false;
            *url = copy;
            return true;
        }
        default: return false;
    }
}

/* --- The natives ------------------------------------------------------------------------------ */

static bool ta_url_invalid(ta_tinyscript_executor *state)
{
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid URL");
}

/* new URL(url, base): the API URL parser's record as a URL object of the new target's prototype. */
static bool ta_url_construct_url(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    ta_url_context context = {state};
    ta_url_record url;
    ta_url_arguments arguments = ta_url_arguments_of(call->args);
    int result = ta_url_parse_arguments(&context, &arguments, &url);
    if (result == TA_URL_ERROR) return false;
    if (result == TA_URL_FAILURE) return ta_url_invalid(state);
    return ta_url_object(&context, &url, prototype);
}

/* URL.parse (a URL object over URL.prototype, or null) and URL.canParse (whether it parses). */
static bool ta_url_static(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_url_context context = {state};
    ta_url_record url;
    ta_url_arguments arguments = ta_url_arguments_of(call->args);
    int result = ta_url_parse_arguments(&context, &arguments, &url);
    if (result == TA_URL_ERROR) return false;
    if (call->id == TA_NATIVE_STATIC_URL_CANPARSE) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, result == TA_URL_OK));
    if (result == TA_URL_FAILURE) return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    ta_binary64 prototype;
    return ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_URL), &prototype) && ta_url_object(&context, &url, prototype);
}

/* A new URLSearchParams of the URL (undefined for one of its own) with the prototype, pushed;
 * its box, or NULL when it failed. */
typedef struct {
    ta_binary64 url, prototype;
} ta_params_shape;

static ta_params_box *ta_params_object(ta_tinyscript_executor *state, ta_params_shape shape)
{
    ta_params_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_params_box));
    if (!box) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return NULL;
    }
    *box = (ta_params_box){.ordinary = {.prototype = shape.prototype, .indices = TA_INDICES_NONE}, .url = shape.url,
        .list = ta_pack_value(TA_STRING, INT32_MIN)};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_URLSEARCHPARAMS}}))
        return NULL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state))) ? box : NULL;
}

/* A URL's getters and setters, toString and toJSON. */
static bool ta_url_member(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_url_box *box = ta_url_at_value(state, call->receiver);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a URL");
    uint32_t id = call->id;
    if (id == TA_NATIVE_GET_URL_HREF || id == TA_NATIVE_PROTO_URL_TOSTRING || id == TA_NATIVE_PROTO_URL_TOJSON)
        return ta_push_slot(state, box->href);
    if (id == TA_NATIVE_GET_URL_SEARCHPARAMS) {
        if (ta_tag_kind(box->params.bits) != TA_VOID) return ta_push_slot(state, box->params);
        ta_binary64 prototype;
        if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_URLSEARCHPARAMS), &prototype)) return false;
        if (!ta_params_object(state, (ta_params_shape){call->receiver, prototype})) return false;
        box = ta_url_at_value(state, call->receiver);
        box->params = *ta_peek(state, 0);
        return true;
    }
    ta_url_context context = {state};
    ta_url_record url;
    if (ta_url_record_of(&context, box, &url) != TA_URL_OK) return false;
    bool setter = id == TA_NATIVE_SET_URL_HREF || id == TA_NATIVE_SET_URL_PROTOCOL || id == TA_NATIVE_SET_URL_USERNAME ||
        id == TA_NATIVE_SET_URL_PASSWORD || id == TA_NATIVE_SET_URL_HOST || id == TA_NATIVE_SET_URL_HOSTNAME ||
        id == TA_NATIVE_SET_URL_PORT || id == TA_NATIVE_SET_URL_PATHNAME || id == TA_NATIVE_SET_URL_SEARCH || id == TA_NATIVE_SET_URL_HASH;
    if (!setter) return ta_url_get(&context, id, &url);
    ta_string_view text;
    if (!ta_url_argument(state, call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0), &text)) return false;
    ta_bytes value = text.units;
    if (id == TA_NATIVE_SET_URL_HREF) {
        ta_url_span span;
        if (!ta_url_points_of(&context, (ta_url_source){value, true}, &span)) return false;
        int result = ta_url_parse(&context, &(ta_url_input){span, NULL, TA_URL_NO_OVERRIDE}, &url);
        if (result == TA_URL_ERROR) return false;
        if (result == TA_URL_FAILURE) return ta_url_invalid(state);
    } else if (!ta_url_set(&context, &url, (ta_url_setter){id, value})) return false;
    box = ta_url_at_value(state, call->receiver);
    return ta_url_store(&context, box, &url) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* A string of the units, pushed. */
static bool ta_url_push_units(ta_tinyscript_executor *state, ta_bytes units)
{
    ta_buffer *storage = ta_new_units(state, units.length / 2);
    if (!storage) return false;
    if (units.length) ta_copy(storage->data, units.data, units.length);
    return ta_finish_units(state, storage);
}

/* A value's string as a list entry's units (USVString: ToString; the lone surrogates are replaced
 * when the list is serialized, and compare as they are). */
static bool ta_url_entry_text(ta_url_context *context, ta_binary64 value, ta_bytes *units)
{
    ta_string_view view;
    if (!ta_url_argument(context->state, value, &view)) return false;
    ta_bytes text = view.units;
    /* USVString: a lone surrogate becomes U+FFFD now, so the entry is what was stored. */
    uint8_t *copy = ta_allocate(ta_heap_arena(context->state), text.length + 1, 1);
    if (!copy) return ta_runtime_error(context->state, TA_TINYSCRIPT_LIMIT);
    size_t written = 0;
    for (size_t at = 0; at < text.length / 2;) {
        uint32_t c = ta_url_next_point(text, &at);
        uint32_t lead = c >= 0x10000 ? 0xD800 + ((c - 0x10000) >> 10) : c, trail = 0xDC00 + ((c - 0x10000) & 0x3FF);
        copy[written++] = (uint8_t)lead;
        copy[written++] = (uint8_t)(lead >> 8);
        if (c >= 0x10000) {
            copy[written++] = (uint8_t)trail;
            copy[written++] = (uint8_t)(trail >> 8);
        }
    }
    *units = (ta_bytes){copy, written};
    return true;
}

/* The pairs of an array of [name, value] arrays. */
static bool ta_params_from_array(ta_url_context *context, ta_binary64 init, ta_url_list *list)
{
    ta_tinyscript_executor *state = context->state;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(init));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t i = 0; i < array->length; ++i) {
        ta_binary64 item = {.bits = ta_array_element(state, array, i)};
        if (ta_tag_kind(item.bits) != TA_ARRAY) {
            if (ta_object_type(ta_tag_kind(item.bits)))
                return ta_unsupported(state, "a URLSearchParams pair that is an iterable other than an array");
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Each query pair must be an iterable [name, value] tuple");
        }
        const ta_array *pair_array = ta_array_at(state, ta_unpack_scalar(item));
        if (!pair_array || pair_array->length != 2)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Each query pair must be an iterable [name, value] tuple");
        ta_url_pair pair;
        if (!ta_url_entry_text(context, (ta_binary64){.bits = ta_array_element(state, pair_array, 0)}, &pair.name) ||
            !ta_url_entry_text(context, (ta_binary64){.bits = ta_array_element(state, pair_array, 1)}, &pair.value) ||
            !ta_url_list_add(context, list, pair)) return false;
        array = ta_array_at(state, ta_unpack_scalar(init));
    }
    return true;
}

/* The pairs of a record<USVString, USVString>: its own enumerable string keys, in order, each
 * value converted; an accessor is refused, since a native calls no guest code. */
static bool ta_params_from_record(ta_url_context *context, ta_binary64 init, ta_url_list *list)
{
    ta_tinyscript_executor *state = context->state;
    ta_own_source own = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, init, &own) || !ta_order_properties(state, (ta_own_listing){&own, TA_INTRINSIC_REFLECT_KEYS}, &order))
        return ta_unsupported(state, "a URLSearchParams made from this kind of object");
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair slot;
        if (!ta_own_slot_value(state, (ta_own_position){&own, ta_ordered_slot(&own, &order, i)}, &slot)) return false;
        unsigned group = ta_own_group(&slot.key, TA_INTRINSIC_REFLECT_KEYS);
        if (slot.key.hidden || (group != TA_INDEX_KEY && group != TA_TEXT_KEY)) continue;
        ta_accessor_descriptor accessor;
        if (ta_accessor_pair(state, slot.value, &accessor)) return ta_unsupported(state, "a URLSearchParams made from a record with an accessor");
        ta_url_pair pair;
        ta_binary64 key = ta_pack_value(slot.key.type, slot.key.value);
        if (!ta_url_entry_text(context, key, &pair.name) || !ta_url_entry_text(context, (ta_binary64){.bits = slot.value}, &pair.value) ||
            !ta_url_list_add(context, list, pair)) return false;
    }
    return true;
}

bool ta_params_iterates(ta_tinyscript_executor *state, ta_binary64 init)
{
    uint8_t kind = ta_tag_kind(init.bits);
    if (!ta_object_type(kind) || kind == TA_ARRAY || ta_params_at(state, init) || ta_url_at_value(state, init)) return false;
    if (kind != TA_RECORD) return true;
    ta_key iterator = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    uint64_t found;
    return ta_chain_lookup(state, (ta_key_query){init, &iterator}, &found) && ta_tag_kind(found) != TA_VOID;
}

/* new URLSearchParams(init) (URL standard 6.2): an init that is an iterable other than an array or
 * a URLSearchParams (ta_params_iterates) is listed into an array in bytecode first (builtins/iterator.ts, iterCollect). */
static bool ta_params_construct(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    ta_url_context context = {state};
    ta_binary64 init = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_url_list list = {0};
    uint8_t kind = ta_tag_kind(init.bits);
    const ta_params_box *other = ta_params_at(state, init);
    if (kind == TA_VOID) {
    } else if (other) {
        if (!ta_params_list(&context, other, &list)) return false;
    } else if (kind == TA_ARRAY) {
        if (!ta_params_from_array(&context, init, &list)) return false;
    } else if (ta_params_iterates(state, init)) {
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP); /* iterCollect lists it first */
    } else if (kind == TA_RECORD && !ta_url_at_value(state, init)) {
        if (!ta_params_from_record(&context, init, &list)) return false;
    } else {
        ta_string_view text;
        if (!ta_url_argument(state, init, &text)) return false;
        ta_bytes units = text.units;
        if (units.length >= 2 && units.data[0] == '?' && units.data[1] == 0) units = (ta_bytes){units.data + 2, units.length - 2};
        ta_url_text bytes = {0};
        if (!ta_url_utf8(&context, units, &bytes) || !ta_url_form_parse(&context, ta_url_bytes(&bytes), &list)) return false;
    }
    ta_params_box *box = ta_params_object(state, (ta_params_shape){ta_pack_value(TA_VOID, 0), prototype});
    if (!box) return false;
    ta_binary64 made = ta_pop_slot(state);
    return ta_params_update(&context, ta_params_at(state, made), &list) && ta_push_slot(state, made);
}

bool ta_params_entry(ta_tinyscript_executor *state, ta_binary64 params, ta_params_pair *entry)
{
    ta_params_box *box = ta_params_at(state, params);
    const ta_object *object = !box && ta_tag_kind(params.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(params), TA_OBJECT_RECORD) : NULL;
    if (object && object->value.ordinary.brand == TA_BRAND_HEADERS) return ta_headers_pair(state, params, entry);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a URLSearchParams");
    ta_url_context context = {state};
    ta_url_list list;
    if (!ta_params_list(&context, box, &list)) return false;
    entry->present = entry->index < list.count;
    if (!entry->present) return true;
    ta_url_pair pair = list.pairs[entry->index];
    if (!ta_url_push_units(state, pair.name)) return false;
    entry->name = ta_pop_slot(state);
    if (!ta_url_push_units(state, pair.value)) return false;
    entry->value = ta_pop_slot(state);
    return true;
}

static bool ta_url_same(ta_bytes a, ta_bytes b)
{
    return ta_equal(a, b);
}

/* URLSearchParams's methods and its size. */
static bool ta_params_member(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_params_box *box = ta_params_at(state, call->receiver);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a URLSearchParams");
    ta_url_context context = {state};
    ta_url_list list;
    if (!ta_params_list(&context, box, &list)) return false;
    uint32_t id = call->id;
    ta_native_arguments args = call->args;
    if (id == TA_NATIVE_GET_URLSEARCHPARAMS_SIZE) return ta_push_slot(state, ta_pack_value(TA_NUMBER, list.count));
    if (id == TA_NATIVE_PROTO_URLSEARCHPARAMS_TOSTRING) {
        ta_url_text text = {0};
        return ta_url_form_serialize(&context, &list, &text) && ta_url_push_text(state, ta_url_bytes(&text));
    }
    if (id == TA_NATIVE_PROTO_URLSEARCHPARAMS_ENTRIES || id == TA_NATIVE_PROTO_URLSEARCHPARAMS_KEYS || id == TA_NATIVE_PROTO_URLSEARCHPARAMS_VALUES)
        return ta_pairs_iterator(state, &(ta_pairs_iteration){call->receiver, id == TA_NATIVE_PROTO_URLSEARCHPARAMS_KEYS ? TA_ITER_KEYS :
            id == TA_NATIVE_PROTO_URLSEARCHPARAMS_VALUES ? TA_ITER_VALUES : TA_ITER_ENTRIES});
    if (id == TA_NATIVE_PROTO_URLSEARCHPARAMS_SORT) {
        for (uint32_t i = 1; i < list.count; ++i) { /* Stable, by the names' code units. */
            ta_url_pair pair = list.pairs[i];
            uint32_t j = i;
            for (; j > 0; --j) {
                ta_bytes a = list.pairs[j - 1].name, b = pair.name;
                size_t shared = a.length < b.length ? a.length : b.length, k = 0;
                int order = 0;
                for (; k < shared && !order; k += 2) {
                    uint32_t x = (uint32_t)a.data[k] | (uint32_t)a.data[k + 1] << 8, y = (uint32_t)b.data[k] | (uint32_t)b.data[k + 1] << 8;
                    order = x < y ? -1 : x > y ? 1 : 0;
                }
                if (!order) order = a.length > b.length ? 1 : 0;
                if (order <= 0) break;
                list.pairs[j] = list.pairs[j - 1];
            }
            list.pairs[j] = pair;
        }
        return ta_params_update(&context, box, &list) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    uint32_t required = id == TA_NATIVE_PROTO_URLSEARCHPARAMS_APPEND || id == TA_NATIVE_PROTO_URLSEARCHPARAMS_SET ? 2 : 1;
    if (args.count < required) return ta_language_error(state, TA_ERROR_TYPEERROR, "Not enough arguments");
    ta_bytes name, value = {0};
    bool has_value = args.count > 1 && ta_tag_kind(args.values[1].bits) != TA_VOID;
    if (!ta_url_entry_text(&context, args.values[0], &name) || (has_value && !ta_url_entry_text(&context, args.values[1], &value))) return false;
    if (required == 2 && !has_value && !ta_url_entry_text(&context, args.values[1], &value)) return false;
    switch (id) {
        case TA_NATIVE_PROTO_URLSEARCHPARAMS_APPEND:
            return ta_url_list_add(&context, &list, (ta_url_pair){name, value}) && ta_params_update(&context, box, &list) &&
                ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        case TA_NATIVE_PROTO_URLSEARCHPARAMS_DELETE:
        case TA_NATIVE_PROTO_URLSEARCHPARAMS_HAS: {
            uint32_t kept = 0;
            bool found = false;
            for (uint32_t i = 0; i < list.count; ++i) {
                bool match = ta_url_same(list.pairs[i].name, name) && (!has_value || ta_url_same(list.pairs[i].value, value));
                found = found || match;
                if (!match) list.pairs[kept++] = list.pairs[i];
            }
            if (id == TA_NATIVE_PROTO_URLSEARCHPARAMS_HAS) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, found));
            list.count = kept;
            return ta_params_update(&context, box, &list) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        }
        case TA_NATIVE_PROTO_URLSEARCHPARAMS_GET:
            for (uint32_t i = 0; i < list.count; ++i)
                if (ta_url_same(list.pairs[i].name, name)) return ta_url_push_units(state, list.pairs[i].value);
            return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
        case TA_NATIVE_PROTO_URLSEARCHPARAMS_GETALL: {
            uint32_t count = 0;
            for (uint32_t i = 0; i < list.count; ++i) count += ta_url_same(list.pairs[i].name, name);
            uint64_t *values = ta_allocate(ta_heap_arena(state), (count ? count : 1) * sizeof *values, _Alignof(uint64_t));
            ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
            if (!values || !array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            uint32_t at = 0;
            for (uint32_t i = 0; i < list.count; ++i) {
                if (!ta_url_same(list.pairs[i].name, name)) continue;
                if (!ta_url_push_units(state, list.pairs[i].value)) return false;
                values[at++] = ta_pop_slot(state).bits;
            }
            *array = (ta_array){.length = count,
                .elements = {.mapped = true, .dense = true, .size = count, .used = count, .capacity = count ? count : 1, .values = values}};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
            return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
        }
        case TA_NATIVE_PROTO_URLSEARCHPARAMS_SET: {
            uint32_t kept = 0;
            bool set = false;
            for (uint32_t i = 0; i < list.count; ++i) {
                if (!ta_url_same(list.pairs[i].name, name)) list.pairs[kept++] = list.pairs[i];
                else if (!set) {
                    list.pairs[kept++] = (ta_url_pair){name, value};
                    set = true;
                }
            }
            list.count = kept;
            if (!set && !ta_url_list_add(&context, &list, (ta_url_pair){name, value})) return false;
            return ta_params_update(&context, box, &list) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_url_construct(ta_tinyscript_executor *state, const ta_web_call *call)
{
    return call->id == TA_NATIVE_GLOBAL_URL ? ta_url_construct_url(state, call) : ta_params_construct(state, call);
}

/* A member of a prototype, in WebIDL's order: a method, or an accessor's getter and setter (0 for
 * none). They are listed here, in that order, which the natives' ids do not keep; the methods and
 * the accessors are one list, as the interfaces interleave them. */
typedef struct {
    const char *name;
    uint16_t method, getter, setter;
} ta_url_member_entry;

/* URL.prototype's members, then URLSearchParams.prototype's from TA_URL_PARAMS_FIRST on. */
static const ta_url_member_entry ta_url_members[] = {
    {"toString", TA_NATIVE_PROTO_URL_TOSTRING, 0, 0}, {"href", 0, TA_NATIVE_GET_URL_HREF, TA_NATIVE_SET_URL_HREF},
    {"origin", 0, TA_NATIVE_GET_URL_ORIGIN, 0}, {"protocol", 0, TA_NATIVE_GET_URL_PROTOCOL, TA_NATIVE_SET_URL_PROTOCOL},
    {"username", 0, TA_NATIVE_GET_URL_USERNAME, TA_NATIVE_SET_URL_USERNAME},
    {"password", 0, TA_NATIVE_GET_URL_PASSWORD, TA_NATIVE_SET_URL_PASSWORD}, {"host", 0, TA_NATIVE_GET_URL_HOST, TA_NATIVE_SET_URL_HOST},
    {"hostname", 0, TA_NATIVE_GET_URL_HOSTNAME, TA_NATIVE_SET_URL_HOSTNAME}, {"port", 0, TA_NATIVE_GET_URL_PORT, TA_NATIVE_SET_URL_PORT},
    {"pathname", 0, TA_NATIVE_GET_URL_PATHNAME, TA_NATIVE_SET_URL_PATHNAME},
    {"search", 0, TA_NATIVE_GET_URL_SEARCH, TA_NATIVE_SET_URL_SEARCH}, {"searchParams", 0, TA_NATIVE_GET_URL_SEARCHPARAMS, 0},
    {"hash", 0, TA_NATIVE_GET_URL_HASH, TA_NATIVE_SET_URL_HASH}, {"toJSON", TA_NATIVE_PROTO_URL_TOJSON, 0, 0},
    {"size", 0, TA_NATIVE_GET_URLSEARCHPARAMS_SIZE, 0}, {"append", TA_NATIVE_PROTO_URLSEARCHPARAMS_APPEND, 0, 0},
    {"delete", TA_NATIVE_PROTO_URLSEARCHPARAMS_DELETE, 0, 0}, {"get", TA_NATIVE_PROTO_URLSEARCHPARAMS_GET, 0, 0},
    {"getAll", TA_NATIVE_PROTO_URLSEARCHPARAMS_GETALL, 0, 0}, {"has", TA_NATIVE_PROTO_URLSEARCHPARAMS_HAS, 0, 0},
    {"set", TA_NATIVE_PROTO_URLSEARCHPARAMS_SET, 0, 0}, {"sort", TA_NATIVE_PROTO_URLSEARCHPARAMS_SORT, 0, 0},
    {"entries", TA_NATIVE_PROTO_URLSEARCHPARAMS_ENTRIES, 0, 0}, {"forEach", TA_NATIVE_PROTO_URLSEARCHPARAMS_FOREACH, 0, 0},
    {"keys", TA_NATIVE_PROTO_URLSEARCHPARAMS_KEYS, 0, 0}, {"values", TA_NATIVE_PROTO_URLSEARCHPARAMS_VALUES, 0, 0},
    {"toString", TA_NATIVE_PROTO_URLSEARCHPARAMS_TOSTRING, 0, 0},
};
enum { TA_URL_PARAMS_FIRST = 14, TA_URL_MEMBER_COUNT = sizeof ta_url_members / sizeof ta_url_members[0] };

static bool ta_url_params_id(uint32_t id)
{
    for (size_t i = TA_URL_PARAMS_FIRST; i < TA_URL_MEMBER_COUNT; ++i)
        if (ta_url_members[i].method == id || ta_url_members[i].getter == id) return true;
    return false;
}

bool ta_url_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    switch (call->id) {
        case TA_NATIVE_GLOBAL_URL: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor URL requires 'new'");
        case TA_NATIVE_GLOBAL_URLSEARCHPARAMS: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor URLSearchParams requires 'new'");
        case TA_NATIVE_STATIC_URL_PARSE: case TA_NATIVE_STATIC_URL_CANPARSE: return ta_url_static(state, call);
        default: break;
    }
    return ta_url_params_id(call->id) ? ta_params_member(state, call) : ta_url_member(state, call);
}

/* URL.prototype or URLSearchParams.prototype, over Object.prototype: the constructor, then its
 * members, enumerable and configurable as WebIDL's operations and attributes are, and
 * @@toStringTag; its handle pushed. */
bool ta_url_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool url = native == TA_NATIVE_GLOBAL_URL;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}))
        return false;
    for (size_t index = url ? 0 : TA_URL_PARAMS_FIRST; index < (url ? TA_URL_PARAMS_FIRST : TA_URL_MEMBER_COUNT); ++index) {
        const ta_url_member_entry *member = &ta_url_members[index];
        ta_key key;
        if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NATIVE, member->method).bits};
        if (!member->method) {
            ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, member->getter),
                member->setter ? ta_pack_value(TA_NATIVE, member->setter) : ta_pack_value(TA_VOID, 0)};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
            pair.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        }
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    if (!url && !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR),
                                                                                         .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_URLSEARCHPARAMS_ENTRIES)}))
        return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(url ? "URL" : "URLSearchParams")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}
