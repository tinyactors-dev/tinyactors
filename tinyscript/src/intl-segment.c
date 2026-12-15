/* Text segmentation for Intl.Segmenter (UAX #29, Unicode 17.0.0): grapheme cluster, word and
 * sentence boundaries of UTF-16 text, apart from any executor. Whether a position is a boundary is
 * decided from the text around it alone, looking back as far as the rules need, so a boundary is
 * found from any position in either direction. Words have no dictionary: an ideograph or kana is a
 * word of its own. The break properties come from src/intl-segment.inc (tools/intl-segment-data.mjs). */
#include "intl.h"
#include "intl-segment.inc"

/* The bits beside a class in the tables. */
enum { TA_SEG_G_CLASS = 15, TA_SEG_G_PICTOGRAPHIC = 16, TA_SEG_G_INCB_SHIFT = 5 };
enum { TA_SEG_INCB_CONSONANT = 1, TA_SEG_INCB_EXTEND = 2, TA_SEG_INCB_LINKER = 3 };
enum { TA_SEG_W_CLASS = 31, TA_SEG_W_PICTOGRAPHIC = 32, TA_SEG_W_IDEOGRAPH = 64 };

typedef struct { const uint32_t *ranges; size_t count; } ta_seg_table;

static unsigned ta_seg_lookup(ta_seg_table table, uint32_t point)
{
    size_t low = 0, high = table.count;
    while (high - low > 1) {
        size_t middle = (low + high) / 2;
        if (table.ranges[middle] >> 8 <= point) low = middle;
        else high = middle;
    }
    return table.ranges[low] & 0xffu;
}

static const ta_seg_table ta_seg_tables[] = {
    {ta_segment_grapheme, sizeof ta_segment_grapheme / sizeof ta_segment_grapheme[0]},
    {ta_segment_word, sizeof ta_segment_word / sizeof ta_segment_word[0]},
    {ta_segment_sentence, sizeof ta_segment_sentence / sizeof ta_segment_sentence[0]},
};

static uint32_t ta_seg_unit(ta_bytes units, uint32_t index) { return units.data[2 * index] | (uint32_t)units.data[2 * index + 1] << 8; }
static uint32_t ta_seg_length(ta_bytes units) { return (uint32_t)(units.length / 2); }

/* The code point starting at index, and the index after it. */
static uint32_t ta_seg_point_at(ta_bytes units, uint32_t index, uint32_t *next)
{
    uint32_t unit = ta_seg_unit(units, index);
    *next = index + 1;
    if (unit >= 0xd800 && unit < 0xdc00 && index + 1 < ta_seg_length(units)) {
        uint32_t low = ta_seg_unit(units, index + 1);
        if (low >= 0xdc00 && low < 0xe000) {
            *next = index + 2;
            return 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00);
        }
    }
    return unit;
}

/* The start of the code point ending at index (index > 0). */
static uint32_t ta_seg_point_start(ta_bytes units, uint32_t index)
{
    uint32_t unit = ta_seg_unit(units, index - 1);
    if (unit >= 0xdc00 && unit < 0xe000 && index >= 2) {
        uint32_t high = ta_seg_unit(units, index - 2);
        if (high >= 0xd800 && high < 0xdc00) return index - 2;
    }
    return index - 1;
}

/* The properties of the code point starting at index, and the one ending at it. */
typedef struct { ta_bytes units; ta_segment_granularity granularity; } ta_seg_context;

static unsigned ta_seg_after(const ta_seg_context *context, uint32_t index)
{
    uint32_t next;
    return ta_seg_lookup(ta_seg_tables[context->granularity], ta_seg_point_at(context->units, index, &next));
}

static unsigned ta_seg_before(const ta_seg_context *context, uint32_t index)
{
    return ta_seg_after(context, ta_seg_point_start(context->units, index));
}

/* ---- Grapheme clusters (UAX #29, 3.1.1) ---- */

static bool ta_seg_grapheme_break(const ta_seg_context *context, uint32_t index)
{
    unsigned before = ta_seg_before(context, index), after = ta_seg_after(context, index);
    unsigned b = before & TA_SEG_G_CLASS, a = after & TA_SEG_G_CLASS;
    if (b == TA_SEGMENT_GRAPHEME_CR && a == TA_SEGMENT_GRAPHEME_LF) return false; /* GB3 */
    if (b == TA_SEGMENT_GRAPHEME_CONTROL || b == TA_SEGMENT_GRAPHEME_CR || b == TA_SEGMENT_GRAPHEME_LF) return true; /* GB4 */
    if (a == TA_SEGMENT_GRAPHEME_CONTROL || a == TA_SEGMENT_GRAPHEME_CR || a == TA_SEGMENT_GRAPHEME_LF) return true; /* GB5 */
    if (b == TA_SEGMENT_GRAPHEME_L && (a == TA_SEGMENT_GRAPHEME_L || a == TA_SEGMENT_GRAPHEME_V || a == TA_SEGMENT_GRAPHEME_LV ||
                                       a == TA_SEGMENT_GRAPHEME_LVT)) return false; /* GB6 */
    if ((b == TA_SEGMENT_GRAPHEME_LV || b == TA_SEGMENT_GRAPHEME_V) && (a == TA_SEGMENT_GRAPHEME_V || a == TA_SEGMENT_GRAPHEME_T)) return false; /* GB7 */
    if ((b == TA_SEGMENT_GRAPHEME_LVT || b == TA_SEGMENT_GRAPHEME_T) && a == TA_SEGMENT_GRAPHEME_T) return false; /* GB8 */
    if (a == TA_SEGMENT_GRAPHEME_EXTEND || a == TA_SEGMENT_GRAPHEME_ZWJ || a == TA_SEGMENT_GRAPHEME_SPACINGMARK) return false; /* GB9, GB9a */
    if (b == TA_SEGMENT_GRAPHEME_PREPEND) return false; /* GB9b */
    if (after >> TA_SEG_G_INCB_SHIFT == TA_SEG_INCB_CONSONANT) {
        /* GB9c: Consonant [Extend Linker]* Linker [Extend Linker]* × Consonant. */
        bool linker = false;
        for (uint32_t at = index; at > 0; at = ta_seg_point_start(context->units, at)) {
            unsigned incb = ta_seg_before(context, at) >> TA_SEG_G_INCB_SHIFT;
            if (incb == TA_SEG_INCB_LINKER) linker = true;
            else if (incb == TA_SEG_INCB_CONSONANT) {
                if (linker) return false;
                break;
            } else if (incb != TA_SEG_INCB_EXTEND) break;
        }
    }
    if (b == TA_SEGMENT_GRAPHEME_ZWJ && (after & TA_SEG_G_PICTOGRAPHIC)) {
        /* GB11: ExtPict Extend* ZWJ × ExtPict. */
        for (uint32_t at = ta_seg_point_start(context->units, index); at > 0; at = ta_seg_point_start(context->units, at)) {
            unsigned previous = ta_seg_before(context, at);
            if (previous & TA_SEG_G_PICTOGRAPHIC) return false;
            if ((previous & TA_SEG_G_CLASS) != TA_SEGMENT_GRAPHEME_EXTEND) break;
        }
    }
    if (b == TA_SEGMENT_GRAPHEME_REGIONAL_INDICATOR && a == TA_SEGMENT_GRAPHEME_REGIONAL_INDICATOR) {
        /* GB12, GB13: pairs of regional indicators. */
        unsigned count = 0;
        for (uint32_t at = index; at > 0 && (ta_seg_before(context, at) & TA_SEG_G_CLASS) == TA_SEGMENT_GRAPHEME_REGIONAL_INDICATOR;
             at = ta_seg_point_start(context->units, at)) ++count;
        return count % 2 == 0;
    }
    return true; /* GB999 */
}

/* ---- Words (UAX #29, 4.1.1) ---- */

static bool ta_seg_ignorable_word(unsigned value)
{
    unsigned c = value & TA_SEG_W_CLASS;
    return c == TA_SEGMENT_WORD_EXTEND || c == TA_SEGMENT_WORD_FORMAT || c == TA_SEGMENT_WORD_ZWJ;
}

/* WB4: the class of the character before index skipping Extend, Format and ZWJ (*at its start), or
 * of the one from index on, skipping them after it; -1 at either end. */
static int ta_seg_word_back(const ta_seg_context *context, uint32_t *at)
{
    while (*at > 0) {
        *at = ta_seg_point_start(context->units, *at);
        unsigned value = ta_seg_after(context, *at);
        if (!ta_seg_ignorable_word(value) || *at == 0) return (int)(value & TA_SEG_W_CLASS);
    }
    return -1;
}

static int ta_seg_word_forward(const ta_seg_context *context, uint32_t *at)
{
    uint32_t length = ta_seg_length(context->units);
    if (*at >= length) return -1;
    uint32_t next;
    unsigned value = ta_seg_lookup(ta_seg_tables[TA_SEGMENT_WORD], ta_seg_point_at(context->units, *at, &next));
    *at = next;
    while (*at < length) {
        unsigned following = ta_seg_lookup(ta_seg_tables[TA_SEGMENT_WORD], ta_seg_point_at(context->units, *at, &next));
        if (!ta_seg_ignorable_word(following)) break;
        *at = next;
    }
    return (int)(value & TA_SEG_W_CLASS);
}

static bool ta_seg_ahletter(int c) { return c == TA_SEGMENT_WORD_ALETTER || c == TA_SEGMENT_WORD_HEBREW_LETTER; }
static bool ta_seg_midnumletq(int c) { return c == TA_SEGMENT_WORD_MIDNUMLET || c == TA_SEGMENT_WORD_SINGLE_QUOTE; }

static bool ta_seg_word_break(const ta_seg_context *context, uint32_t index)
{
    unsigned before = ta_seg_before(context, index), after = ta_seg_after(context, index);
    int b = (int)(before & TA_SEG_W_CLASS), a = (int)(after & TA_SEG_W_CLASS);
    if (b == TA_SEGMENT_WORD_CR && a == TA_SEGMENT_WORD_LF) return false; /* WB3 */
    if (b == TA_SEGMENT_WORD_NEWLINE || b == TA_SEGMENT_WORD_CR || b == TA_SEGMENT_WORD_LF) return true; /* WB3a */
    if (a == TA_SEGMENT_WORD_NEWLINE || a == TA_SEGMENT_WORD_CR || a == TA_SEGMENT_WORD_LF) return true; /* WB3b */
    if (b == TA_SEGMENT_WORD_ZWJ && (after & TA_SEG_W_PICTOGRAPHIC)) return false; /* WB3c */
    if (b == TA_SEGMENT_WORD_WSEGSPACE && a == TA_SEGMENT_WORD_WSEGSPACE) return false; /* WB3d */
    if (ta_seg_ignorable_word(after)) return false; /* WB4 */
    /* The characters around the position with WB4's ignorables skipped: two before, two after. */
    uint32_t back = index, forward = index;
    int b1 = ta_seg_word_back(context, &back), b2 = ta_seg_word_back(context, &back);
    int a1 = ta_seg_word_forward(context, &forward), a2 = ta_seg_word_forward(context, &forward);
    if (ta_seg_ahletter(b1) && ta_seg_ahletter(a1)) return false; /* WB5 */
    if (ta_seg_ahletter(b1) && (a1 == TA_SEGMENT_WORD_MIDLETTER || ta_seg_midnumletq(a1)) && ta_seg_ahletter(a2)) return false; /* WB6 */
    if (ta_seg_ahletter(b2) && (b1 == TA_SEGMENT_WORD_MIDLETTER || ta_seg_midnumletq(b1)) && ta_seg_ahletter(a1)) return false; /* WB7 */
    if (b1 == TA_SEGMENT_WORD_HEBREW_LETTER && a1 == TA_SEGMENT_WORD_SINGLE_QUOTE) return false; /* WB7a */
    if (b1 == TA_SEGMENT_WORD_HEBREW_LETTER && a1 == TA_SEGMENT_WORD_DOUBLE_QUOTE && a2 == TA_SEGMENT_WORD_HEBREW_LETTER) return false; /* WB7b */
    if (b2 == TA_SEGMENT_WORD_HEBREW_LETTER && b1 == TA_SEGMENT_WORD_DOUBLE_QUOTE && a1 == TA_SEGMENT_WORD_HEBREW_LETTER) return false; /* WB7c */
    if (b1 == TA_SEGMENT_WORD_NUMERIC && a1 == TA_SEGMENT_WORD_NUMERIC) return false; /* WB8 */
    if (ta_seg_ahletter(b1) && a1 == TA_SEGMENT_WORD_NUMERIC) return false; /* WB9 */
    if (b1 == TA_SEGMENT_WORD_NUMERIC && ta_seg_ahletter(a1)) return false; /* WB10 */
    if (b2 == TA_SEGMENT_WORD_NUMERIC && (b1 == TA_SEGMENT_WORD_MIDNUM || ta_seg_midnumletq(b1)) && a1 == TA_SEGMENT_WORD_NUMERIC) return false; /* WB11 */
    if (b1 == TA_SEGMENT_WORD_NUMERIC && (a1 == TA_SEGMENT_WORD_MIDNUM || ta_seg_midnumletq(a1)) && a2 == TA_SEGMENT_WORD_NUMERIC) return false; /* WB12 */
    if (b1 == TA_SEGMENT_WORD_KATAKANA && a1 == TA_SEGMENT_WORD_KATAKANA) return false; /* WB13 */
    if ((ta_seg_ahletter(b1) || b1 == TA_SEGMENT_WORD_NUMERIC || b1 == TA_SEGMENT_WORD_KATAKANA || b1 == TA_SEGMENT_WORD_EXTENDNUMLET) &&
        a1 == TA_SEGMENT_WORD_EXTENDNUMLET) return false; /* WB13a */
    if (b1 == TA_SEGMENT_WORD_EXTENDNUMLET && (ta_seg_ahletter(a1) || a1 == TA_SEGMENT_WORD_NUMERIC || a1 == TA_SEGMENT_WORD_KATAKANA))
        return false; /* WB13b */
    if (b1 == TA_SEGMENT_WORD_REGIONAL_INDICATOR && a1 == TA_SEGMENT_WORD_REGIONAL_INDICATOR) {
        /* WB15, WB16: pairs of regional indicators. */
        unsigned count = 0;
        uint32_t at = index;
        while (ta_seg_word_back(context, &at) == TA_SEGMENT_WORD_REGIONAL_INDICATOR) ++count;
        return count % 2 == 0;
    }
    return true; /* WB999 */
}

/* ---- Sentences (UAX #29, 5.1.1) ---- */

/* SB5: the class before index skipping Extend and Format (*at at its start); -1 at the start. */
static int ta_seg_sentence_back(const ta_seg_context *context, uint32_t *at)
{
    while (*at > 0) {
        *at = ta_seg_point_start(context->units, *at);
        unsigned c = ta_seg_after(context, *at);
        if ((c != TA_SEGMENT_SENTENCE_EXTEND && c != TA_SEGMENT_SENTENCE_FORMAT) || *at == 0) return (int)c;
    }
    return -1;
}

static bool ta_seg_parasep(int c) { return c == TA_SEGMENT_SENTENCE_SEP || c == TA_SEGMENT_SENTENCE_CR || c == TA_SEGMENT_SENTENCE_LF; }
static bool ta_seg_saterm(int c) { return c == TA_SEGMENT_SENTENCE_ATERM || c == TA_SEGMENT_SENTENCE_STERM; }

static bool ta_seg_sentence_break(const ta_seg_context *context, uint32_t index)
{
    int b = (int)ta_seg_before(context, index), a = (int)ta_seg_after(context, index);
    if (b == TA_SEGMENT_SENTENCE_CR && a == TA_SEGMENT_SENTENCE_LF) return false; /* SB3 */
    if (ta_seg_parasep(b)) return true; /* SB4 */
    if (a == TA_SEGMENT_SENTENCE_EXTEND || a == TA_SEGMENT_SENTENCE_FORMAT) return false; /* SB5 */
    uint32_t back = index;
    int b1 = ta_seg_sentence_back(context, &back);
    uint32_t before_b1 = back;
    int b2 = ta_seg_sentence_back(context, &before_b1);
    if (b1 == TA_SEGMENT_SENTENCE_ATERM && a == TA_SEGMENT_SENTENCE_NUMERIC) return false; /* SB6 */
    if ((b2 == TA_SEGMENT_SENTENCE_UPPER || b2 == TA_SEGMENT_SENTENCE_LOWER) && b1 == TA_SEGMENT_SENTENCE_ATERM && a == TA_SEGMENT_SENTENCE_UPPER)
        return false; /* SB7 */
    /* SATerm Close* Sp* before the position, or Close* without Sp. */
    bool spaces = false;
    int c = b1;
    uint32_t at = back;
    while (c == TA_SEGMENT_SENTENCE_SP) spaces = true, c = ta_seg_sentence_back(context, &at);
    while (c == TA_SEGMENT_SENTENCE_CLOSE) c = ta_seg_sentence_back(context, &at);
    if (!ta_seg_saterm(c)) return false; /* SB998 */
    if (c == TA_SEGMENT_SENTENCE_ATERM) {
        /* SB8: ... × ( ¬(OLetter | Upper | Lower | ParaSep | SATerm) )* Lower. */
        uint32_t length = ta_seg_length(context->units), next;
        for (uint32_t ahead = index; ahead < length; ahead = next) {
            int d = (int)ta_seg_lookup(ta_seg_tables[TA_SEGMENT_SENTENCE], ta_seg_point_at(context->units, ahead, &next));
            if (d == TA_SEGMENT_SENTENCE_LOWER) return false;
            if (d == TA_SEGMENT_SENTENCE_OLETTER || d == TA_SEGMENT_SENTENCE_UPPER || ta_seg_parasep(d) || ta_seg_saterm(d)) break;
        }
    }
    if (a == TA_SEGMENT_SENTENCE_SCONTINUE || ta_seg_saterm(a)) return false; /* SB8a */
    if (!spaces && (a == TA_SEGMENT_SENTENCE_CLOSE || a == TA_SEGMENT_SENTENCE_SP || ta_seg_parasep(a))) return false; /* SB9 */
    if (a == TA_SEGMENT_SENTENCE_SP || ta_seg_parasep(a)) return false; /* SB10 */
    return true; /* SB11 */
}

/* ---- Boundaries ---- */

static bool ta_seg_break(const ta_seg_context *context, uint32_t index)
{
    uint32_t length = ta_seg_length(context->units);
    if (index == 0 || index >= length) return true;
    uint32_t unit = ta_seg_unit(context->units, index);
    if (unit >= 0xdc00 && unit < 0xe000 && ta_seg_point_start(context->units, index + 1) == index - 1) return false; /* inside a pair */
    switch (context->granularity) {
        case TA_SEGMENT_GRAPHEME: return ta_seg_grapheme_break(context, index);
        case TA_SEGMENT_WORD: return ta_seg_word_break(context, index);
        default: return ta_seg_sentence_break(context, index);
    }
}

uint32_t ta_segment_next(const ta_segment_text *text, uint32_t from)
{
    ta_seg_context context = {text->units, text->granularity};
    uint32_t length = ta_seg_length(text->units), index = from, next;
    if (index >= length) return length;
    ta_seg_point_at(text->units, index, &next);
    for (index = next; index < length && !ta_seg_break(&context, index); index = next) ta_seg_point_at(text->units, index, &next);
    return index;
}

uint32_t ta_segment_start(const ta_segment_text *text, uint32_t at)
{
    ta_seg_context context = {text->units, text->granularity};
    uint32_t index = at;
    while (index > 0 && !ta_seg_break(&context, index)) index = ta_seg_point_start(text->units, index);
    return index;
}

bool ta_segment_word_like(const ta_segment_text *text, uint32_t start, uint32_t end)
{
    uint32_t next;
    for (uint32_t index = start; index < end; index = next) {
        unsigned value = ta_seg_lookup(ta_seg_tables[TA_SEGMENT_WORD], ta_seg_point_at(text->units, index, &next));
        unsigned c = value & TA_SEG_W_CLASS;
        if ((value & TA_SEG_W_IDEOGRAPH) || ta_seg_ahletter((int)c) || c == TA_SEGMENT_WORD_NUMERIC || c == TA_SEGMENT_WORD_KATAKANA)
            return true;
    }
    return false;
}
