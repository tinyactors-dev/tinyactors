/* Built-in Temporal (p4-temporal): the namespace, its constructors and prototypes, the conversions
 * of arguments and options, Temporal.Duration and Temporal.Now. builtin-temporal-types.c holds the
 * dates, times, instants and zoned date-times. The family is built only when a program names
 * Temporal (d-intrinsic-families); a program that does not pays nothing for it. */
#include "intl-builtin.h"

_Static_assert(sizeof(ta_temporal_slots) <= sizeof(((ta_temporal_box *)0)->slots), "Temporal slots fit the box");

/* The types: constructor, first and last member, kind and @@toStringTag. */
typedef struct { uint16_t constructor, first, last; uint8_t kind; const char *tag; } ta_temporal_type;
static const ta_temporal_type ta_temporal_types[] = {
    {TA_NATIVE_TEMPORAL_DURATION, TA_NATIVE_TEMPORAL_DURATION_FROM, TA_NATIVE_TEMPORAL_DURATION_VALUEOF, TA_TEMPORAL_DURATION, "Temporal.Duration"},
    {TA_NATIVE_TEMPORAL_INSTANT, TA_NATIVE_TEMPORAL_INSTANT_FROM, TA_NATIVE_TEMPORAL_INSTANT_TOZONEDDATETIMEISO, TA_TEMPORAL_INSTANT, "Temporal.Instant"},
    {TA_NATIVE_TEMPORAL_PLAINDATE, TA_NATIVE_TEMPORAL_PLAINDATE_FROM, TA_NATIVE_TEMPORAL_PLAINDATE_VALUEOF, TA_TEMPORAL_PLAIN_DATE, "Temporal.PlainDate"},
    {TA_NATIVE_TEMPORAL_PLAINDATETIME, TA_NATIVE_TEMPORAL_PLAINDATETIME_FROM, TA_NATIVE_TEMPORAL_PLAINDATETIME_TOPLAINTIME, TA_TEMPORAL_PLAIN_DATE_TIME,
     "Temporal.PlainDateTime"},
    {TA_NATIVE_TEMPORAL_PLAINMONTHDAY, TA_NATIVE_TEMPORAL_PLAINMONTHDAY_FROM, TA_NATIVE_TEMPORAL_PLAINMONTHDAY_TOPLAINDATE, TA_TEMPORAL_PLAIN_MONTH_DAY,
     "Temporal.PlainMonthDay"},
    {TA_NATIVE_TEMPORAL_PLAINTIME, TA_NATIVE_TEMPORAL_PLAINTIME_FROM, TA_NATIVE_TEMPORAL_PLAINTIME_VALUEOF, TA_TEMPORAL_PLAIN_TIME, "Temporal.PlainTime"},
    {TA_NATIVE_TEMPORAL_PLAINYEARMONTH, TA_NATIVE_TEMPORAL_PLAINYEARMONTH_FROM, TA_NATIVE_TEMPORAL_PLAINYEARMONTH_TOPLAINDATE, TA_TEMPORAL_PLAIN_YEAR_MONTH,
     "Temporal.PlainYearMonth"},
    {TA_NATIVE_TEMPORAL_ZONEDDATETIME, TA_NATIVE_TEMPORAL_ZONEDDATETIME_FROM, TA_NATIVE_TEMPORAL_ZONEDDATETIME_TOPLAINDATETIME,
     TA_TEMPORAL_ZONED_DATE_TIME, "Temporal.ZonedDateTime"},
};
enum { TA_TEMPORAL_TYPE_COUNT = sizeof ta_temporal_types / sizeof ta_temporal_types[0] };

bool ta_temporal_native(uint32_t id)
{
    return id >= TA_NATIVE_TEMPORAL_DURATION && id <= TA_NATIVE_TEMPORAL_DATE_TOTEMPORALINSTANT;
}

static const ta_temporal_type *ta_temporal_type_of(uint32_t id)
{
    for (unsigned index = 0; index < TA_TEMPORAL_TYPE_COUNT; ++index)
        if (id == ta_temporal_types[index].constructor || (id >= ta_temporal_types[index].first && id <= ta_temporal_types[index].last))
            return &ta_temporal_types[index];
    return NULL;
}

bool ta_temporal_constructor(uint32_t id)
{
    for (unsigned index = 0; index < TA_TEMPORAL_TYPE_COUNT; ++index)
        if (id == ta_temporal_types[index].constructor) return true;
    return false;
}

static uint32_t ta_temporal_constructor_of(ta_temporal_kind kind)
{
    for (unsigned index = 0; index < TA_TEMPORAL_TYPE_COUNT; ++index)
        if (ta_temporal_types[index].kind == kind) return ta_temporal_types[index].constructor;
    return 0;
}

/* The statics, which sit on the constructor rather than its prototype. */
static bool ta_temporal_static(uint32_t id)
{
    switch (id) {
        case TA_NATIVE_TEMPORAL_DURATION_FROM: case TA_NATIVE_TEMPORAL_DURATION_COMPARE: case TA_NATIVE_TEMPORAL_INSTANT_FROM:
        case TA_NATIVE_TEMPORAL_INSTANT_FROMEPOCHMILLISECONDS: case TA_NATIVE_TEMPORAL_INSTANT_FROMEPOCHNANOSECONDS:
        case TA_NATIVE_TEMPORAL_INSTANT_COMPARE: case TA_NATIVE_TEMPORAL_PLAINDATE_FROM: case TA_NATIVE_TEMPORAL_PLAINDATE_COMPARE:
        case TA_NATIVE_TEMPORAL_PLAINDATETIME_FROM: case TA_NATIVE_TEMPORAL_PLAINDATETIME_COMPARE: case TA_NATIVE_TEMPORAL_PLAINMONTHDAY_FROM:
        case TA_NATIVE_TEMPORAL_PLAINTIME_FROM: case TA_NATIVE_TEMPORAL_PLAINTIME_COMPARE: case TA_NATIVE_TEMPORAL_PLAINYEARMONTH_FROM:
        case TA_NATIVE_TEMPORAL_PLAINYEARMONTH_COMPARE: case TA_NATIVE_TEMPORAL_ZONEDDATETIME_FROM: case TA_NATIVE_TEMPORAL_ZONEDDATETIME_COMPARE:
            return true;
        default: return false;
    }
}

/* A getter's property name: its function's name without "get ". */
static bool ta_temporal_getter(uint32_t id, ta_bytes *name)
{
    const ta_native_method *method = ta_native_method_at(id);
    if (method->length < 8 || method->name[0] != 'g' || method->name[1] != 'e' || method->name[2] != 't' || method->name[3] != ' ')
        return false;
    *name = ta_text(method->name + 4);
    return true;
}

static bool ta_temporal_tag(ta_tinyscript_executor *state, ta_record *record, const char *tag)
{
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    key.read_only = true;
    return ta_ascii_value(state, ta_text(tag)) && ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = ta_pop_slot(state)});
}

/* A prototype: the constructor, its methods, its getters as accessors, and @@toStringTag; its
 * handle pushed. */
static bool ta_temporal_prototype(ta_tinyscript_executor *state, const ta_temporal_type *type)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, type->constructor)})) return false;
    for (uint32_t id = type->first; id <= type->last; ++id) {
        if (ta_temporal_static(id)) continue;
        ta_bytes name;
        ta_property_entry entry = {.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)};
        if (ta_temporal_getter(id, &name)) {
            ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, id), ta_pack_value(TA_VOID, 0)};
            if (!ta_ascii_value(state, name) || !ta_property_key(state, ta_pop_slot(state), &entry.key) ||
                !ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
            entry.value = ta_pack_value(TA_ACCESSOR, ta_pop(state));
        }
        if (!ta_hidden_field(state, ta_new_record_at(state, handle), entry)) return false;
    }
    return ta_temporal_tag(state, ta_new_record_at(state, handle), type->tag) && ta_push(state, handle);
}

bool ta_temporal_constructor_properties(ta_tinyscript_executor *state, ta_record *record, uint32_t native)
{
    const ta_temporal_type *type = ta_temporal_type_of(native);
    double handle = record->identity;
    if (!type || !ta_temporal_prototype(state, type)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    key.read_only = key.permanent = true;
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = key, .value = ta_pack_value(TA_RECORD, ta_pop(state))}))
        return false;
    for (uint32_t id = type->first; id <= type->last; ++id)
        if (ta_temporal_static(id) &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    return true;
}

/* A field named by ASCII text. */
bool ta_temporal_named_field(ta_tinyscript_executor *state, ta_temporal_field field, ta_binary64 value)
{
    ta_key key;
    return ta_ascii_value(state, ta_text(field.name)) && ta_property_key(state, ta_pop_slot(state), &key) &&
        ta_hidden_field(state, ta_new_record_at(state, field.handle), (ta_property_entry){.key = key, .value = value});
}

bool ta_temporal_build(ta_tinyscript_executor *state)
{
    const ta_record *global = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL));
    if (!global) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_key name;
    uint64_t existing;
    if (!ta_ascii_value(state, ta_text("Temporal")) || !ta_property_key(state, ta_pop_slot(state), &name)) return false;
    if (ta_record_own(global, &name, &existing)) return true;
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double space = ta_pop(state);
    for (unsigned index = 0; index < TA_TEMPORAL_TYPE_COUNT; ++index) {
        ta_binary64 constructor = ta_pack_value(TA_NATIVE, ta_temporal_types[index].constructor);
        if (!ta_function_properties(state, &constructor) ||
            !ta_hidden_field(state, ta_new_record_at(state, space), (ta_property_entry){.key = ta_native_key(ta_temporal_types[index].constructor),
                .value = ta_pack_value(TA_NATIVE, ta_temporal_types[index].constructor)})) return false;
    }
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double now = ta_pop(state);
    for (uint32_t id = TA_NATIVE_TEMPORAL_NOW_INSTANT; id <= TA_NATIVE_TEMPORAL_NOW_PLAINTIMEISO; ++id)
        if (!ta_hidden_field(state, ta_new_record_at(state, now), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    if (!ta_temporal_tag(state, ta_new_record_at(state, now), "Temporal.Now") ||
        !ta_temporal_named_field(state, (ta_temporal_field){space, "Now"}, ta_pack_value(TA_RECORD, now)) ||
        !ta_temporal_tag(state, ta_new_record_at(state, space), "Temporal")) return false;
    ta_new_record_at(state, space)->builtin_namespace = true;
    ta_record *writable = ta_writable_record_key(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL)), &name);
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_hidden_field(state, writable, (ta_property_entry){.key = name, .value = ta_pack_value(TA_RECORD, space)});
}

/* --- Objects ------------------------------------------------------------------------------------ */

ta_temporal_slots *ta_temporal_at(const ta_tinyscript_executor *state, ta_binary64 value, ta_temporal_kind kind)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_TEMPORAL) return NULL;
    ta_temporal_slots *slots = (ta_temporal_slots *)(void *)((ta_temporal_box *)object->value.ordinary.record)->slots;
    return !kind || slots->kind == kind ? slots : NULL;
}

bool ta_temporal_object(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 new_target)
{
    if (ta_tag_kind(new_target.bits) == TA_VOID) new_target = ta_pack_value(TA_NATIVE, ta_temporal_constructor_of((ta_temporal_kind)slots->kind));
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, new_target, &prototype)) return false;
    if (!ta_object_type(ta_tag_kind(prototype.bits))) {
        ta_binary64 base = ta_pack_value(TA_NATIVE, ta_temporal_constructor_of((ta_temporal_kind)slots->kind));
        if (!ta_constructor_prototype(state, base, &prototype)) return false;
    }
    ta_temporal_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_temporal_box));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_temporal_box){.ordinary = {.prototype = prototype, .indices = TA_INDICES_NONE}};
    *(ta_temporal_slots *)(void *)box->slots = *slots;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_TEMPORAL}}))
        return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* --- Conversions -------------------------------------------------------------------------------- */

bool ta_temporal_get(ta_tinyscript_executor *state, ta_temporal_property property, ta_binary64 *value)
{
    ta_accessor_call call = {0};
    if (!ta_push_slot(state, property.object) || !ta_ascii_value(state, ta_text(property.name)) ||
        !ta_property_access_plan(state, (ta_property_access_request){TA_INTRINSIC_PROPERTY_READ, NULL}, &call))
        return false;
    if (call.target.bits) {
        /* A getter: a Temporal one runs here (a Temporal prototype given as a property bag); a
         * guest getter or a Proxy's get trap is journaled (d-native-coercion-replay). */
        static const char reason[] = "a Temporal argument whose property is a getter or a Proxy trap (a native calls no guest code)";
        (void)ta_pop_slot(state); /* the plan's placeholder */
        if (call.trap) {
            /* The trap's arguments: the target, the key and the proxy whose handler has the trap. */
            ta_binary64 proxy = ta_pop_slot(state), key = ta_pop_slot(state);
            (void)ta_pop_slot(state);
            if ((call.trap & ~(unsigned)TA_TRAP_CHECKED) != TA_TRAP_GET || !ta_proxy_object(state, proxy)) return ta_unsupported(state, reason);
            return ta_replay_trap_get(state, &(ta_trap_read){proxy, key, reason}, value);
        }
        if (ta_tag_kind(call.target.bits) != TA_NATIVE && ta_callable(call.target))
            return ta_replay_invoke(state, &(ta_replay_invocation){call.target, call.receiver, reason}, value);
        if (ta_tag_kind(call.target.bits) != TA_NATIVE || !ta_temporal_native((uint32_t)call.target.bits))
            return ta_unsupported(state, reason);
        if (!ta_temporal_method(state, &(ta_temporal_call){(uint32_t)call.target.bits, call.receiver, {NULL, 0}})) return false;
    }
    *value = ta_pop_slot(state);
    return true;
}

bool ta_temporal_range_error(ta_tinyscript_executor *state, const char *message)
{
    return ta_language_error(state, TA_ERROR_RANGEERROR, message);
}

bool ta_temporal_type_error(ta_tinyscript_executor *state, const char *message)
{
    return ta_language_error(state, TA_ERROR_TYPEERROR, message);
}

bool ta_temporal_number(ta_tinyscript_executor *state, ta_binary64 value, double *number)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER) {
        *number = value.number;
        return true;
    }
    if (ta_tag_kind(value.bits) == TA_BIGINT || ta_tag_kind(value.bits) == TA_SYMBOL)
        return ta_temporal_type_error(state, "Cannot convert a BigInt or a Symbol to a number");
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
    *number = ta_pop(state);
    return true;
}

static double ta_truncate_number(double value)
{
    if (!(value < 9007199254740992.0 && value > -9007199254740992.0)) return value;
    double integer = (double)(int64_t)value;
    return integer == 0 ? 0 : integer;
}

bool ta_temporal_integer(ta_tinyscript_executor *state, ta_binary64 value, double *integer)
{
    double number;
    if (!ta_temporal_number(state, value, &number)) return false;
    if (number != number || number - number != 0) return ta_temporal_range_error(state, "Expected a finite number");
    *integer = ta_truncate_number(number);
    return true;
}

bool ta_temporal_integral(ta_tinyscript_executor *state, ta_binary64 value, double *integer)
{
    double number;
    if (!ta_temporal_number(state, value, &number)) return false;
    if (number != number || number - number != 0 || ta_truncate_number(number) != number)
        return ta_temporal_range_error(state, "Expected an integral number");
    *integer = number == 0 ? 0 : number;
    return true;
}

bool ta_temporal_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string)
{
    if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_temporal_type_error(state, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, value)) return false;
    *string = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

bool ta_temporal_units(ta_tinyscript_executor *state, ta_binary64 string, ta_bytes *units)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *units = view.units;
    return true;
}

/* Whether a string's units are the ASCII text. */
static bool ta_units_are(ta_bytes units, const char *text)
{
    size_t length = 0;
    while (text[length]) ++length;
    if (units.length != 2 * length) return false;
    for (size_t index = 0; index < length; ++index)
        if (units.data[2 * index] != (uint8_t)text[index] || units.data[2 * index + 1]) return false;
    return true;
}

bool ta_temporal_push_text(ta_tinyscript_executor *state, const ta_temporal_text *text)
{
    return ta_ascii_value(state, (ta_bytes){(const uint8_t *)text->characters, text->length});
}

/* --- Options ------------------------------------------------------------------------------------ */

bool ta_temporal_options(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *options)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind != TA_VOID && !ta_object_type(kind)) return ta_temporal_type_error(state, "Options must be an object");
    *options = value;
    return true;
}

/* GetOption for a string among choices: undefined gives fallback; otherwise the index in choices,
 * or a RangeError. */
bool ta_temporal_option(ta_tinyscript_executor *state, const ta_option_request *request, int *choice)
{
    *choice = request->fallback;
    if (ta_tag_kind(request->options.bits) == TA_VOID) return true;
    ta_binary64 value, string;
    ta_bytes units;
    if (!ta_temporal_get(state, (ta_temporal_property){request->options, request->name}, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (!ta_temporal_string(state, value, &string) || !ta_temporal_units(state, string, &units)) return false;
    for (int index = 0; request->choices[index]; ++index)
        if (ta_units_are(units, request->choices[index])) {
            *choice = index;
            return true;
        }
    return ta_temporal_range_error(state, "Invalid option value");
}

static const char *const ta_rounding_modes[] = {"ceil", "floor", "expand", "trunc", "halfCeil", "halfFloor", "halfExpand", "halfTrunc", "halfEven", NULL};

bool ta_temporal_rounding_mode(ta_tinyscript_executor *state, ta_rounding_request request, ta_rounding_mode *mode)
{
    int choice;
    if (!ta_temporal_option(state, &(ta_option_request){request.options, "roundingMode", ta_rounding_modes, (int)request.fallback}, &choice))
        return false;
    *mode = (ta_rounding_mode)choice;
    return true;
}

bool ta_temporal_overflow(ta_tinyscript_executor *state, ta_binary64 options, ta_overflow *overflow)
{
    static const char *const choices[] = {"constrain", "reject", NULL};
    int choice;
    if (!ta_temporal_option(state, &(ta_option_request){options, "overflow", choices, 0}, &choice)) return false;
    *overflow = (ta_overflow)choice;
    return true;
}

bool ta_temporal_increment(ta_tinyscript_executor *state, ta_binary64 options, double *increment)
{
    *increment = 1;
    if (ta_tag_kind(options.bits) == TA_VOID) return true;
    ta_binary64 value;
    if (!ta_temporal_get(state, (ta_temporal_property){options, "roundingIncrement"}, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (!ta_temporal_integer(state, value, increment)) return false;
    if (*increment < 1 || *increment > 1e9) return ta_temporal_range_error(state, "roundingIncrement out of range");
    return true;
}

bool ta_temporal_digits(ta_tinyscript_executor *state, ta_binary64 options, int *digits)
{
    *digits = -1;
    if (ta_tag_kind(options.bits) == TA_VOID) return true;
    ta_binary64 value, string;
    ta_bytes units;
    if (!ta_temporal_get(state, (ta_temporal_property){options, "fractionalSecondDigits"}, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (ta_tag_kind(value.bits) != TA_NUMBER) {
        if (!ta_temporal_string(state, value, &string) || !ta_temporal_units(state, string, &units)) return false;
        if (!ta_units_are(units, "auto")) return ta_temporal_range_error(state, "Invalid fractionalSecondDigits");
        return true;
    }
    double number = value.number;
    if (number != number || number - number != 0) return ta_temporal_range_error(state, "Invalid fractionalSecondDigits");
    double floor = (double)(int64_t)number;
    if (floor > number) floor -= 1;
    if (floor < 0 || floor > 9) return ta_temporal_range_error(state, "fractionalSecondDigits out of range");
    *digits = (int)floor;
    return true;
}

static const char *const ta_unit_names[] = {"year", "month", "week", "day", "hour", "minute", "second", "millisecond", "microsecond",
    "nanosecond", "years", "months", "weeks", "days", "hours", "minutes", "seconds", "milliseconds", "microseconds", "nanoseconds", "auto", NULL};

/* ValidateTemporalUnitValue: a unit read is in the request's group, or is auto where it is allowed, or unset. */
static bool ta_unit_allowed(ta_tinyscript_executor *state, const ta_unit_request *request, ta_temporal_unit unit)
{
    if (unit == TA_UNIT_UNSET) return true;
    if (unit == TA_UNIT_AUTO) return request->allow_auto || ta_temporal_range_error(state, "auto is not allowed here");
    if ((request->group == TA_UNITS_DATE && !ta_unit_date(unit)) || (request->group == TA_UNITS_TIME && ta_unit_date(unit)) ||
        (request->group == TA_UNITS_TIME_DAY && ta_unit_calendar(unit)))
        return ta_temporal_range_error(state, "Unit not allowed here");
    return true;
}

bool ta_temporal_unit_option(ta_tinyscript_executor *state, const ta_unit_request *request, ta_temporal_unit *unit)
{
    int choice;
    if (!ta_temporal_option(state, &(ta_option_request){request->options, request->name, ta_unit_names, -1}, &choice)) return false;
    if (choice < 0) {
        if (request->fallback == TA_UNIT_UNSET && request->required) return ta_temporal_range_error(state, "A unit is required");
        *unit = request->fallback;
        return true;
    }
    *unit = choice == 20 ? TA_UNIT_AUTO : (ta_temporal_unit)(choice % 10);
    return ta_unit_allowed(state, request, *unit);
}

static int64_t ta_power_of_ten(int exponent)
{
    int64_t value = 1;
    while (exponent-- > 0) value *= 10;
    return value;
}

ta_precision ta_temporal_precision(ta_temporal_unit smallest, int digits)
{
    switch (smallest) {
        case TA_UNIT_MINUTE: return (ta_precision){-2, TA_UNIT_MINUTE, 1};
        case TA_UNIT_SECOND: return (ta_precision){0, TA_UNIT_SECOND, 1};
        case TA_UNIT_MILLISECOND: return (ta_precision){3, TA_UNIT_MILLISECOND, 1};
        case TA_UNIT_MICROSECOND: return (ta_precision){6, TA_UNIT_MICROSECOND, 1};
        case TA_UNIT_NANOSECOND: return (ta_precision){9, TA_UNIT_NANOSECOND, 1};
        default: break;
    }
    if (digits < 0) return (ta_precision){-1, TA_UNIT_NANOSECOND, 1};
    if (digits == 0) return (ta_precision){0, TA_UNIT_SECOND, 1};
    if (digits <= 3) return (ta_precision){digits, TA_UNIT_MILLISECOND, (double)ta_power_of_ten(3 - digits)};
    if (digits <= 6) return (ta_precision){digits, TA_UNIT_MICROSECOND, (double)ta_power_of_ten(6 - digits)};
    return (ta_precision){digits, TA_UNIT_NANOSECOND, (double)ta_power_of_ten(9 - digits)};
}

/* MaximumTemporalDurationRoundingIncrement: 0 for none. */
static double ta_maximum_increment(ta_temporal_unit unit)
{
    if (unit <= TA_UNIT_DAY) return 0;
    if (unit == TA_UNIT_HOUR) return 24;
    if (unit <= TA_UNIT_SECOND) return 60;
    return 1000;
}

bool ta_temporal_validate_increment(ta_tinyscript_executor *state, ta_increment_check check)
{
    double maximum = check.inclusive ? check.dividend : check.dividend - 1;
    if (check.increment > maximum) return ta_temporal_range_error(state, "roundingIncrement out of range");
    double quotient = check.dividend / check.increment;
    if (quotient != (double)(int64_t)quotient) return ta_temporal_range_error(state, "roundingIncrement does not divide its unit");
    return true;
}

bool ta_temporal_difference_settings(ta_tinyscript_executor *state, const ta_difference_request *request, ta_difference_settings *settings)
{
    /* GetDifferenceSettings: every option is read before any is validated. */
    ta_binary64 options = request->options;
    ta_unit_request any = {options, "largestUnit", TA_UNITS_DATE_TIME, TA_UNIT_UNSET, true, false};
    ta_temporal_unit largest, smallest;
    if (!ta_temporal_unit_option(state, &any, &largest) || !ta_temporal_increment(state, options, &settings->rounding.increment) ||
        !ta_temporal_rounding_mode(state, (ta_rounding_request){options, TA_ROUND_TRUNC}, &settings->rounding.mode)) return false;
    any.name = "smallestUnit";
    if (!ta_temporal_unit_option(state, &any, &smallest) ||
        !ta_unit_allowed(state, &(ta_unit_request){.group = request->group, .allow_auto = true}, largest)) return false;
    if (largest == TA_UNIT_UNSET) largest = TA_UNIT_AUTO;
    if (largest != TA_UNIT_AUTO && largest > request->smallest_allowed) return ta_temporal_range_error(state, "largestUnit not allowed");
    if (request->since) settings->rounding.mode = ta_negate_rounding_mode(settings->rounding.mode);
    if (!ta_unit_allowed(state, &(ta_unit_request){.group = request->group}, smallest)) return false;
    if (smallest == TA_UNIT_UNSET) smallest = request->fallback_smallest;
    if (smallest > request->smallest_allowed) return ta_temporal_range_error(state, "smallestUnit not allowed");
    ta_temporal_unit default_largest = request->default_largest < smallest ? request->default_largest : smallest;
    if (largest == TA_UNIT_AUTO) largest = default_largest;
    if (largest > smallest) return ta_temporal_range_error(state, "largestUnit is smaller than smallestUnit");
    double maximum = ta_maximum_increment(smallest);
    if (maximum != 0 && !ta_temporal_validate_increment(state, (ta_increment_check){settings->rounding.increment, maximum, false})) return false;
    settings->largest = largest;
    settings->rounding.unit = smallest;
    return true;
}

/* --- Durations ------------------------------------------------------------------------------------ */

static const char *const ta_duration_names[] = {"years", "months", "weeks", "days", "hours", "minutes", "seconds", "milliseconds",
    "microseconds", "nanoseconds"};

bool ta_temporal_duration_object(ta_tinyscript_executor *state, const ta_duration *duration, ta_binary64 new_target)
{
    if (!ta_duration_valid(duration)) return ta_temporal_range_error(state, "Invalid duration");
    ta_temporal_slots slots = {.kind = TA_TEMPORAL_DURATION};
    slots.value.duration = *duration;
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index)
        if (slots.value.duration.field[index] == 0) slots.value.duration.field[index] = 0;
    return ta_temporal_object(state, &slots, new_target);
}

/* ToTemporalPartialDurationRecord: the fields an object names, in alphabetical order, over the
 * duration's; any tells whether it named one. */
typedef struct { ta_duration duration; bool any; } ta_partial;
static bool ta_partial_duration(ta_tinyscript_executor *state, ta_binary64 object, ta_partial *partial)
{
    ta_duration *duration = &partial->duration;
    bool *any = &partial->any;
    static const uint8_t order[] = {TA_DURATION_DAYS, TA_DURATION_HOURS, TA_DURATION_MICROSECONDS, TA_DURATION_MILLISECONDS,
        TA_DURATION_MINUTES, TA_DURATION_MONTHS, TA_DURATION_NANOSECONDS, TA_DURATION_SECONDS, TA_DURATION_WEEKS, TA_DURATION_YEARS};
    *any = false;
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index) {
        ta_binary64 value;
        if (!ta_temporal_get(state, (ta_temporal_property){object, ta_duration_names[order[index]]}, &value)) return false;
        if (ta_tag_kind(value.bits) == TA_VOID) continue;
        if (!ta_temporal_integral(state, value, &duration->field[order[index]])) return false;
        *any = true;
    }
    return true;
}

bool ta_temporal_to_duration(ta_tinyscript_executor *state, ta_binary64 item, ta_duration *duration)
{
    const ta_temporal_slots *slots = ta_temporal_at(state, item, TA_TEMPORAL_DURATION);
    if (slots) {
        *duration = slots->value.duration;
        return true;
    }
    if (ta_tag_kind(item.bits) == TA_STRING) {
        ta_bytes units;
        if (!ta_temporal_units(state, item, &units)) return false;
        if (!ta_iso_parse_duration(units, duration)) return ta_temporal_range_error(state, "Invalid duration string");
        if (!ta_duration_valid(duration)) return ta_temporal_range_error(state, "Invalid duration");
        return true;
    }
    if (!ta_object_type(ta_tag_kind(item.bits))) return ta_temporal_type_error(state, "Expected a duration, an object or a string");
    ta_partial partial = {{{0}}, false};
    if (!ta_partial_duration(state, item, &partial)) return false;
    *duration = partial.duration;
    if (!partial.any) return ta_temporal_type_error(state, "A duration-like object names no duration field");
    if (!ta_duration_valid(duration)) return ta_temporal_range_error(state, "Invalid duration");
    return true;
}

/* AddDurations: the duration plus or minus (sign) the other. */
typedef struct { const ta_duration *duration; ta_binary64 other; int sign; } ta_duration_sum;
static bool ta_duration_add(ta_tinyscript_executor *state, const ta_duration_sum *sum_request)
{
    const ta_duration *duration = sum_request->duration;
    ta_duration other;
    if (!ta_temporal_to_duration(state, sum_request->other, &other)) return false;
    if (sum_request->sign < 0)
        for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index) other.field[index] = -other.field[index];
    ta_temporal_unit first = ta_duration_largest_unit(duration), second = ta_duration_largest_unit(&other);
    ta_temporal_unit largest = first < second ? first : second;
    if (ta_unit_calendar(largest)) return ta_temporal_range_error(state, "Adding durations with years, months or weeks needs a relativeTo");
    ta_internal_duration sum = {{0, 0, 0, 0}, ta_wide_add(ta_duration_internal_days(duration).time, ta_duration_internal_days(&other).time)};
    ta_duration result;
    if (!ta_time_duration_valid(sum.time) || !ta_duration_from_internal(&sum, largest, &result)) return ta_temporal_range_error(state, "Duration out of range");
    return ta_temporal_duration_object(state, &result, ta_pack_value(TA_VOID, 0));
}

/* A date in a calendar, which durations are counted from. */
typedef struct { const ta_calendar *calendar; ta_iso_date date; } ta_calendar_origin;

/* DateDurationDays: a date duration's days counted from a date in its calendar. */
static bool ta_date_duration_days(const ta_calendar_origin *origin, const ta_date_duration *date, double *days)
{
    ta_iso_date relative = origin->date;
    ta_date_duration years_months_weeks = {date->years, date->months, date->weeks, 0};
    if (date->years == 0 && date->months == 0 && date->weeks == 0) {
        *days = date->days;
        return true;
    }
    ta_iso_date later = relative;
    if (!ta_calendar_add(origin->calendar, &(ta_calendar_addition){&years_months_weeks, TA_OVERFLOW_CONSTRAIN}, &later)) return false;
    *days = date->days + (double)(ta_iso_epoch_days(later) - ta_iso_epoch_days(relative));
    return true;
}

/* The relative-to origin as a local date-time (a plain date at midnight, or a zoned date-time's
 * local time in its zone). */
static ta_iso_date_time ta_relative_origin(const ta_tinyscript_executor *state, const ta_relative_to *relative)
{
    if (relative->kind == TA_RELATIVE_PLAIN) return (ta_iso_date_time){relative->date, {0, 0, 0, 0, 0, 0}};
    return ta_temporal_local(state, relative->zone, relative->epoch);
}

/* The origin plus a duration (AddDurationToDateTime in the calendar, constrained), as a local
 * date-time. */
typedef struct { const ta_calendar *calendar; const ta_iso_date_time *origin; } ta_relative_start;
static bool ta_relative_target(const ta_relative_start *start, const ta_duration *duration, ta_iso_date_time *target)
{
    const ta_iso_date_time *origin = start->origin;
    ta_internal_duration internal = ta_duration_internal_days(duration);
    ta_time_sum time = ta_iso_add_time(origin->time, internal.time);
    ta_date_duration date = internal.date;
    date.days = (double)time.days;
    ta_iso_date added = origin->date;
    if (!ta_calendar_add(start->calendar, &(ta_calendar_addition){&date, TA_OVERFLOW_CONSTRAIN}, &added)) return false;
    *target = (ta_iso_date_time){added, time.time};
    return true;
}

static bool ta_duration_compare(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_duration one, two;
    ta_binary64 options;
    ta_relative_to relative;
    if (!ta_temporal_to_duration(state, args.count ? args.values[0] : undefined, &one) ||
        !ta_temporal_to_duration(state, args.count > 1 ? args.values[1] : undefined, &two) ||
        !ta_temporal_options(state, args.count > 2 ? args.values[2] : undefined, &options) ||
        !ta_temporal_relative_to(state, options, &relative)) return false;
    bool same = true;
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index)
        if (one.field[index] != two.field[index]) same = false;
    if (same) return ta_push_slot(state, ta_pack_value(TA_NUMBER, 0));
    ta_temporal_unit first = ta_duration_largest_unit(&one), second = ta_duration_largest_unit(&two);
    ta_internal_duration internal_one = ta_duration_internal(&one), internal_two = ta_duration_internal(&two);
    double days_one = one.field[TA_DURATION_DAYS], days_two = two.field[TA_DURATION_DAYS];
    if (relative.kind == TA_RELATIVE_ZONED && (ta_unit_date(first) || ta_unit_date(second))) {
        ta_wide after_one = relative.epoch, after_two = relative.epoch;
        if (!ta_zoned_add(state, &(ta_zoned_addition){relative.zone, &internal_one, TA_OVERFLOW_CONSTRAIN, relative.calendar}, &after_one) ||
            !ta_zoned_add(state, &(ta_zoned_addition){relative.zone, &internal_two, TA_OVERFLOW_CONSTRAIN, relative.calendar}, &after_two))
            return ta_temporal_range_error(state, "Date out of range");
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_wide_compare(after_one, after_two)));
    }
    if (ta_unit_calendar(first) || ta_unit_calendar(second)) {
        if (relative.kind == TA_RELATIVE_NONE) return ta_temporal_range_error(state, "Comparing calendar units needs a relativeTo");
        ta_iso_date date = relative.kind == TA_RELATIVE_PLAIN ? relative.date : ta_relative_origin(state, &relative).date;
        ta_calendar calendar = ta_calendar_rules(state, relative.calendar);
        ta_calendar_origin from = {&calendar, date};
        if (!ta_date_duration_days(&from, &internal_one.date, &days_one) || !ta_date_duration_days(&from, &internal_two.date, &days_two))
            return ta_temporal_range_error(state, "Date out of range");
    }
    ta_wide day = ta_wide_of(ta_unit_nanoseconds(TA_UNIT_DAY)), days;
    if (!ta_wide_from_number(days_one, &days)) return ta_temporal_range_error(state, "Duration out of range");
    ta_wide time_one = ta_wide_add(internal_one.time, ta_wide_multiply(day, (int64_t)ta_wide_number(days)));
    if (!ta_wide_from_number(days_two, &days)) return ta_temporal_range_error(state, "Duration out of range");
    ta_wide time_two = ta_wide_add(internal_two.time, ta_wide_multiply(day, (int64_t)ta_wide_number(days)));
    /* Add24HourDaysToTimeDuration: the sum stays within the maximum time duration. */
    if (!ta_time_duration_valid(time_one) || !ta_time_duration_valid(time_two)) return ta_temporal_range_error(state, "Duration out of range");
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_wide_compare(time_one, time_two)));
}

/* Rounds or totals a duration relative to an origin (plain or zoned); total is NULL to round. */
typedef struct { const ta_duration *duration; const ta_relative_to *relative; ta_temporal_unit largest; ta_rounding rounding; double *total; } ta_duration_relative;
static bool ta_duration_relative_round(ta_tinyscript_executor *state, const ta_duration_relative *request, ta_duration *out)
{
    const ta_duration *duration = request->duration;
    const ta_relative_to *relative = request->relative;
    ta_internal_duration internal;
    if (relative->kind == TA_RELATIVE_ZONED) {
        ta_wide target = relative->epoch;
        internal = ta_duration_internal(duration);
        if (!ta_zoned_add(state, &(ta_zoned_addition){relative->zone, &internal, TA_OVERFLOW_CONSTRAIN, relative->calendar}, &target)) return ta_temporal_range_error(state, "Date out of range");
        ta_zoned_difference difference = {relative->epoch, target, relative->zone, request->largest, request->rounding, request->total, relative->calendar};
        if (!ta_zoned_difference_rounded(state, &difference, &internal)) return ta_temporal_range_error(state, "Date out of range");
    } else {
        ta_iso_date_time origin = ta_relative_origin(state, relative), target;
        ta_calendar calendar = ta_calendar_rules(state, relative->calendar);
        if (!ta_relative_target(&(ta_relative_start){&calendar, &origin}, duration, &target)) return ta_temporal_range_error(state, "Date out of range");
        ta_relative_rounding settings = {origin, ta_wide_of(0), request->total ? request->rounding.unit : request->largest, request->rounding,
                                         false, state, {TA_ZONE_UTC, 0}, {0}, relative->calendar};
        if (request->total ? !ta_date_time_difference_total(&target, &settings, request->total) :
                             !ta_date_time_difference_rounded(&target, &settings, &internal))
            return ta_temporal_range_error(state, "Date out of range");
    }
    if (request->total) return true;
    /* Relative to a zoned origin, a day is not 24 hours: the time part stays in hours. */
    ta_temporal_unit largest = relative->kind == TA_RELATIVE_ZONED && ta_unit_date(request->largest) ? TA_UNIT_HOUR : request->largest;
    if (!ta_duration_from_internal(&internal, largest, out)) return ta_temporal_range_error(state, "Duration out of range");
    return true;
}

static bool ta_duration_round(ta_tinyscript_executor *state, const ta_duration *duration, ta_binary64 round_to)
{
    ta_binary64 options = round_to;
    if (ta_tag_kind(round_to.bits) == TA_VOID) return ta_temporal_type_error(state, "round requires options");
    ta_temporal_unit smallest = TA_UNIT_UNSET, largest;
    if (ta_tag_kind(round_to.bits) == TA_STRING) {
        if (!ta_new_record(state, NULL, NULL)) return false;
        options = ta_pack_value(TA_RECORD, ta_pop(state));
        if (!ta_temporal_named_field(state, (ta_temporal_field){ta_unpack_scalar(options), "smallestUnit"}, round_to)) return false;
    } else if (!ta_temporal_options(state, round_to, &options)) return false;
    ta_relative_to relative;
    ta_rounding rounding;
    if (!ta_temporal_unit_option(state, &(ta_unit_request){options, "largestUnit", TA_UNITS_DATE_TIME, TA_UNIT_UNSET, true, false}, &largest) ||
        !ta_temporal_relative_to(state, options, &relative) || !ta_temporal_increment(state, options, &rounding.increment) ||
        !ta_temporal_rounding_mode(state, (ta_rounding_request){options, TA_ROUND_HALF_EXPAND}, &rounding.mode) ||
        !ta_temporal_unit_option(state, &(ta_unit_request){options, "smallestUnit", TA_UNITS_DATE_TIME, TA_UNIT_UNSET, false, false}, &smallest))
        return false;
    bool smallest_present = smallest != TA_UNIT_UNSET, largest_present = largest != TA_UNIT_UNSET;
    if (!smallest_present) smallest = TA_UNIT_NANOSECOND;
    ta_temporal_unit existing = ta_duration_largest_unit(duration);
    ta_temporal_unit default_largest = existing < smallest ? existing : smallest;
    if (largest == TA_UNIT_UNSET || largest == TA_UNIT_AUTO) largest = default_largest;
    if (!smallest_present && !largest_present) return ta_temporal_range_error(state, "round needs smallestUnit or largestUnit");
    if (largest > smallest) return ta_temporal_range_error(state, "largestUnit is smaller than smallestUnit");
    double maximum = ta_maximum_increment(smallest);
    if (maximum != 0 && !ta_temporal_validate_increment(state, (ta_increment_check){rounding.increment, maximum, false})) return false;
    if (rounding.increment > 1 && largest != smallest && ta_unit_date(smallest))
        return ta_temporal_range_error(state, "roundingIncrement must be 1 when rounding a date unit within a larger one");
    rounding.unit = smallest;
    ta_duration result;
    if (relative.kind != TA_RELATIVE_NONE) {
        if (!ta_duration_relative_round(state, &(ta_duration_relative){duration, &relative, largest, rounding, NULL}, &result)) return false;
        return ta_temporal_duration_object(state, &result, ta_pack_value(TA_VOID, 0));
    }
    if (ta_unit_calendar(existing) || ta_unit_calendar(largest))
        return ta_temporal_range_error(state, "Rounding years, months or weeks needs a relativeTo");
    ta_internal_duration internal = ta_duration_internal_days(duration);
    if (!ta_round_time_duration(&internal.time, &rounding)) return ta_temporal_range_error(state, "Duration out of range");
    if (smallest == TA_UNIT_DAY) {
        internal.date.days = ta_wide_number(ta_wide_divide(internal.time, ta_wide_of(ta_unit_nanoseconds(TA_UNIT_DAY))).quotient);
        internal.time = ta_wide_of(0);
    }
    if (!ta_duration_from_internal(&internal, largest, &result)) return ta_temporal_range_error(state, "Duration out of range");
    return ta_temporal_duration_object(state, &result, ta_pack_value(TA_VOID, 0));
}

static bool ta_duration_total(ta_tinyscript_executor *state, const ta_duration *duration, ta_binary64 total_of)
{
    ta_binary64 options = total_of;
    if (ta_tag_kind(total_of.bits) == TA_VOID) return ta_temporal_type_error(state, "total requires options");
    if (ta_tag_kind(total_of.bits) == TA_STRING) {
        if (!ta_new_record(state, NULL, NULL)) return false;
        options = ta_pack_value(TA_RECORD, ta_pop(state));
        if (!ta_temporal_named_field(state, (ta_temporal_field){ta_unpack_scalar(options), "unit"}, total_of)) return false;
    } else if (!ta_temporal_options(state, total_of, &options)) return false;
    ta_relative_to relative;
    ta_temporal_unit unit;
    if (!ta_temporal_relative_to(state, options, &relative) ||
        !ta_temporal_unit_option(state, &(ta_unit_request){options, "unit", TA_UNITS_DATE_TIME, TA_UNIT_UNSET, false, true}, &unit)) return false;
    double total;
    if (relative.kind != TA_RELATIVE_NONE) {
        ta_duration unused;
        if (!ta_duration_relative_round(state, &(ta_duration_relative){duration, &relative, unit, {1, unit, TA_ROUND_TRUNC}, &total}, &unused))
            return false;
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, total));
    }
    if (ta_unit_calendar(ta_duration_largest_unit(duration)) || ta_unit_calendar(unit))
        return ta_temporal_range_error(state, "A total in years, months or weeks needs a relativeTo");
    total = ta_wide_ratio(ta_duration_internal_days(duration).time, ta_wide_of(ta_unit_nanoseconds(unit)));
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, total));
}

static bool ta_duration_string(ta_tinyscript_executor *state, const ta_duration *duration, ta_binary64 options_value)
{
    ta_binary64 options;
    int digits;
    ta_rounding_mode mode;
    ta_temporal_unit smallest;
    if (!ta_temporal_options(state, options_value, &options) || !ta_temporal_digits(state, options, &digits) ||
        !ta_temporal_rounding_mode(state, (ta_rounding_request){options, TA_ROUND_TRUNC}, &mode) ||
        !ta_temporal_unit_option(state, &(ta_unit_request){options, "smallestUnit", TA_UNITS_TIME, TA_UNIT_UNSET, false, false}, &smallest))
        return false;
    if (smallest == TA_UNIT_HOUR || smallest == TA_UNIT_MINUTE) return ta_temporal_range_error(state, "smallestUnit must be seconds or smaller");
    ta_precision precision = ta_temporal_precision(smallest, digits);
    ta_duration rounded = *duration;
    if (precision.unit != TA_UNIT_NANOSECOND || precision.increment != 1) {
        ta_temporal_unit largest = ta_duration_largest_unit(duration);
        ta_internal_duration internal = ta_duration_internal(duration);
        ta_rounding rounding = {precision.increment, precision.unit, mode};
        if (!ta_round_time_duration(&internal.time, &rounding) ||
            !ta_duration_from_internal(&internal, largest < TA_UNIT_SECOND ? largest : TA_UNIT_SECOND, &rounded))
            return ta_temporal_range_error(state, "Duration out of range");
    }
    ta_temporal_text text = {.length = 0};
    ta_format_duration(&text, &rounded, precision.digits);
    return ta_temporal_push_text(state, &text);
}

static bool ta_duration_method(ta_tinyscript_executor *state, const ta_temporal_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), first = call->args.count ? call->args.values[0] : undefined;
    if (call->id == TA_NATIVE_TEMPORAL_DURATION_FROM) {
        ta_duration duration;
        return ta_temporal_to_duration(state, first, &duration) && ta_temporal_duration_object(state, &duration, undefined);
    }
    if (call->id == TA_NATIVE_TEMPORAL_DURATION_COMPARE) return ta_duration_compare(state, call->args);
    const ta_temporal_slots *slots = ta_temporal_at(state, call->receiver, TA_TEMPORAL_DURATION);
    if (!slots) return ta_temporal_type_error(state, "this is not a Temporal.Duration");
    ta_duration duration = slots->value.duration;
    if (call->id >= TA_NATIVE_TEMPORAL_DURATION_GET_YEARS && call->id <= TA_NATIVE_TEMPORAL_DURATION_GET_NANOSECONDS)
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, duration.field[call->id - TA_NATIVE_TEMPORAL_DURATION_GET_YEARS]));
    switch (call->id) {
        case TA_NATIVE_TEMPORAL_DURATION_GET_SIGN: return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_duration_sign(&duration)));
        case TA_NATIVE_TEMPORAL_DURATION_GET_BLANK: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_duration_sign(&duration) == 0));
        case TA_NATIVE_TEMPORAL_DURATION_WITH: {
            if (!ta_object_type(ta_tag_kind(first.bits))) return ta_temporal_type_error(state, "with requires an object");
            ta_partial partial = {duration, false};
            if (!ta_partial_duration(state, first, &partial)) return false;
            if (!partial.any) return ta_temporal_type_error(state, "A duration-like object names no duration field");
            return ta_temporal_duration_object(state, &partial.duration, undefined);
        }
        case TA_NATIVE_TEMPORAL_DURATION_NEGATED: case TA_NATIVE_TEMPORAL_DURATION_ABS:
            for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index)
                if (call->id == TA_NATIVE_TEMPORAL_DURATION_NEGATED || duration.field[index] < 0) duration.field[index] = -duration.field[index];
            return ta_temporal_duration_object(state, &duration, undefined);
        case TA_NATIVE_TEMPORAL_DURATION_ADD: return ta_duration_add(state, &(ta_duration_sum){&duration, first, 1});
        case TA_NATIVE_TEMPORAL_DURATION_SUBTRACT: return ta_duration_add(state, &(ta_duration_sum){&duration, first, -1});
        case TA_NATIVE_TEMPORAL_DURATION_ROUND: return ta_duration_round(state, &duration, first);
        case TA_NATIVE_TEMPORAL_DURATION_TOTAL: return ta_duration_total(state, &duration, first);
        case TA_NATIVE_TEMPORAL_DURATION_TOSTRING: return ta_duration_string(state, &duration, first);
        case TA_NATIVE_TEMPORAL_DURATION_TOJSON: case TA_NATIVE_TEMPORAL_DURATION_TOLOCALESTRING:
            return ta_duration_string(state, &duration, undefined);
        default: return ta_temporal_type_error(state, "Temporal.Duration.prototype.valueOf: use compare or toString");
    }
}

static bool ta_duration_construct(ta_tinyscript_executor *state, const ta_temporal_call *call)
{
    ta_duration duration = {{0}};
    for (uint32_t index = 0; index < call->args.count && index < TA_DURATION_FIELDS; ++index)
        if (ta_tag_kind(call->args.values[index].bits) != TA_VOID && !ta_temporal_integral(state, call->args.values[index], &duration.field[index]))
            return false;
    return ta_temporal_duration_object(state, &duration, call->receiver);
}

/* --- Temporal.Now --------------------------------------------------------------------------------- */

/* Temporal.Now: instant is the clock effect, whose reply makes it (ta_temporal_from_clock); the
 * others read the clock through Date.now, journaled (d-native-coercion-replay), after their time
 * zone, and make their result here. */
static bool ta_now(ta_tinyscript_executor *state, const ta_temporal_call *call)
{
    if (call->id == TA_NATIVE_TEMPORAL_NOW_TIMEZONEID) return ta_ascii_value(state, ta_text("UTC"));
    if (call->id == TA_NATIVE_TEMPORAL_NOW_INSTANT) return ta_clock_effect(state, (enum ta_date_form)TA_DATE_TEMPORAL);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), now;
    ta_time_zone zone = {TA_ZONE_UTC, 0};
    if (call->args.count && ta_tag_kind(call->args.values[0].bits) != TA_VOID && !ta_temporal_zone(state, call->args.values[0], &zone)) return false;
    if (!ta_replay_invoke(state, &(ta_replay_invocation){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_DATE_NOW), undefined,
            "Temporal.Now reading the clock outside a call it can make again"}, &now)) return false;
    ta_wide epoch = ta_wide_multiply(ta_wide_of((int64_t)now.number), 1000000);
    ta_temporal_slots slots = {.kind = TA_TEMPORAL_ZONED_DATE_TIME, .zone = zone};
    if (call->id == TA_NATIVE_TEMPORAL_NOW_ZONEDDATETIMEISO) {
        slots.value.epoch = epoch;
        return ta_temporal_object(state, &slots, undefined);
    }
    ta_iso_date_time local = ta_temporal_local(state, zone, epoch);
    slots = (ta_temporal_slots){.kind = call->id == TA_NATIVE_TEMPORAL_NOW_PLAINDATETIMEISO ? TA_TEMPORAL_PLAIN_DATE_TIME :
                                        call->id == TA_NATIVE_TEMPORAL_NOW_PLAINDATEISO ? TA_TEMPORAL_PLAIN_DATE : TA_TEMPORAL_PLAIN_TIME};
    slots.value.plain.date = call->id == TA_NATIVE_TEMPORAL_NOW_PLAINTIMEISO ? (ta_iso_date){1972, 1, 1} : local.date;
    slots.value.plain.time = call->id == TA_NATIVE_TEMPORAL_NOW_PLAINDATEISO ? (ta_iso_time){0, 0, 0, 0, 0, 0} : local.time;
    return ta_temporal_object(state, &slots, undefined);
}

bool ta_temporal_from_clock(ta_tinyscript_executor *state)
{
    ta_temporal_slots slots = {.kind = TA_TEMPORAL_INSTANT};
    slots.value.epoch = ta_wide_multiply(ta_wide_of((int64_t)ta_pop(state)), 1000000);
    return ta_temporal_object(state, &slots, ta_pack_value(TA_VOID, 0));
}

/* --- Dispatch ------------------------------------------------------------------------------------- */

bool ta_temporal_primitive(ta_tinyscript_executor *state, const ta_primitive_call *call)
{
    ta_binary64 receiver = ta_pack_value(TA_RECORD, call->record->identity);
    if (!ta_temporal_method(state, &(ta_temporal_call){(uint32_t)call->method, receiver, {NULL, 0}})) return false;
    *call->result = ta_pop_slot(state);
    return true;
}

bool ta_temporal_method(ta_tinyscript_executor *state, const ta_temporal_call *call)
{
    if (ta_temporal_constructor(call->id)) return ta_temporal_type_error(state, "A Temporal constructor requires 'new'");
    if (call->id >= TA_NATIVE_TEMPORAL_NOW_INSTANT && call->id <= TA_NATIVE_TEMPORAL_NOW_PLAINTIMEISO) return ta_now(state, call);
    if (call->id == TA_NATIVE_TEMPORAL_DATE_TOTEMPORALINSTANT) return ta_temporal_date_instant(state, call->receiver);
    const ta_temporal_type *type = ta_temporal_type_of(call->id);
    if (!type) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (type->kind == TA_TEMPORAL_DURATION) return ta_duration_method(state, call);
    return ta_temporal_type_method(state, call, (ta_temporal_kind)type->kind);
}

bool ta_temporal_construct(ta_tinyscript_executor *state, const ta_temporal_call *call)
{
    const ta_temporal_type *type = ta_temporal_type_of(call->id);
    if (!type) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (type->kind == TA_TEMPORAL_DURATION) return ta_duration_construct(state, call);
    return ta_temporal_type_construct(state, call, (ta_temporal_kind)type->kind);
}
