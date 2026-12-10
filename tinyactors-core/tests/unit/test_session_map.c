/* The host's session map: put, get, backward-shift removal, churn without
 * tombstones, bulk removal by value, trim/shrink, and a refused reserve
 * that leaves the map as it was. */
#include "host/session_map.h"
#include "../support/counting_allocator.h"

static uint32_t occupied_slots(const session_map *map) {
    uint32_t occupied = 0;
    for (uint32_t i = 0; i < map->capacity; i++)
        if (map->keys[i]) occupied++;
    return occupied;
}

static void test_put_get_remove_and_churn(void) {
    counting_allocator allocator;
    counting_init(&allocator);
    session_map map = {0};
    CHECK_EQUAL(session_map_get(&map, 7), TA_NIL);
    session_map_put(&map, 7, TA_NIL); /* removing from an empty map: nothing */
    enum { N = 1000 };
    for (uint64_t k = 1; k <= N; k++) {
        CHECK(session_map_reserve(&map, 1, &allocator.api));
        session_map_put(&map, k << 32 | k, (uint32_t)k);
    }
    CHECK_EQUAL(map.count, N);
    CHECK((uint64_t)map.count * 2 <= map.capacity);
    for (uint64_t k = 1; k <= N; k++)
        CHECK_EQUAL(session_map_get(&map, k << 32 | k), (uint32_t)k);
    CHECK_EQUAL(session_map_get(&map, 5), TA_NIL);
    for (uint64_t k = 1; k <= N; k += 2)
        session_map_put(&map, k << 32 | k, TA_NIL);
    CHECK_EQUAL(map.count, N / 2);
    CHECK_EQUAL(occupied_slots(&map), N / 2); /* zero tombstones */
    session_map_put(&map, 1ull << 32 | 1, 9);
    CHECK_EQUAL(map.count, N / 2 + 1);
    CHECK_EQUAL(session_map_get(&map, 1ull << 32 | 1), 9u);
    session_map_put(&map, 1ull << 32 | 1, TA_NIL);
    uint32_t seen = 0, cursor = 0, value;
    uint64_t key, sum = 0;
    while ((value = session_map_next(&map, &cursor, &key)) != TA_NIL) {
        CHECK_EQUAL(value, (uint32_t)key);
        CHECK(value % 2 == 0);
        sum += value;
        seen++;
    }
    CHECK_EQUAL(seen, N / 2);
    CHECK_EQUAL(sum, (uint64_t)(N / 2) * (N / 2 + 1)); /* 2 + 4 + ... + N */
    for (uint64_t k = 2; k <= N; k += 2)
        CHECK_EQUAL(session_map_get(&map, k << 32 | k), (uint32_t)k);

    /* Churn past capacity at fixed live count: capacity stays flat and zero
     * tombstones accumulate. */
    uint32_t capacity = map.capacity;
    uint64_t live[N / 2];
    for (uint32_t i = 0; i < N / 2; i++)
        live[i] = ((uint64_t)(i + 1) * 2 << 32) | ((uint64_t)(i + 1) * 2);
    for (uint64_t next = N + 1; next <= N + capacity * 2; next++) {
        uint32_t slot = (uint32_t)(next % (N / 2));
        session_map_put(&map, live[slot], TA_NIL);
        CHECK_EQUAL(session_map_get(&map, live[slot]), TA_NIL);
        CHECK(session_map_reserve(&map, 1, &allocator.api));
        live[slot] = (next << 32) | next;
        session_map_put(&map, live[slot], (uint32_t)next);
    }
    CHECK_EQUAL(map.capacity, capacity);
    CHECK_EQUAL(map.count, N / 2);
    CHECK_EQUAL(occupied_slots(&map), N / 2);
    for (uint32_t i = 0; i < N / 2; i++)
        CHECK_EQUAL(session_map_get(&map, live[i]), (uint32_t)live[i]);
    session_map_free(&map, &allocator.api);
    session_map_free(&map, &allocator.api);
    CHECK_EQUAL(allocator.live_bytes, 0);
    CHECK_EQUAL(allocator.allocations, allocator.frees);
}

static void test_remove_value_and_trim(void) {
    counting_allocator allocator;
    counting_init(&allocator);
    session_map map = {0};
    CHECK(session_map_reserve(&map, 600, &allocator.api));
    for (uint64_t k = 1; k <= 600; k++)
        session_map_put(&map, k, (uint32_t)(k <= 16 ? 1 : (k % 2 == 0 ? 7 : 8)));
    uint32_t grown = map.capacity;
    CHECK(grown >= 2048);

    session_map_remove_value(&map, 7);
    CHECK_EQUAL(map.count, 308);
    CHECK_EQUAL(occupied_slots(&map), 308);
    for (uint64_t k = 1; k <= 600; k++) {
        uint32_t want = k <= 16 ? 1u : (k % 2 == 0 ? TA_NIL : 8u);
        CHECK_EQUAL(session_map_get(&map, k), want);
    }

    session_map_remove_value(&map, 8);
    CHECK_EQUAL(map.count, 16);
    CHECK_EQUAL(occupied_slots(&map), 16);

    /* Refused allocation during shrink leaves the map intact. */
    allocator.refuse = 1;
    session_map_trim(&map, &allocator.api);
    CHECK_EQUAL(map.capacity, grown);
    for (uint64_t k = 1; k <= 16; k++)
        CHECK_EQUAL(session_map_get(&map, k), 1u);

    /* Allowed shrink reduces capacity; empty trim frees everything. */
    allocator.refuse = 0;
    session_map_trim(&map, &allocator.api);
    CHECK(map.capacity < grown);
    for (uint64_t k = 1; k <= 16; k++)
        CHECK_EQUAL(session_map_get(&map, k), 1u);

    session_map_remove_value(&map, 1);
    session_map_trim(&map, &allocator.api);
    CHECK_EQUAL(map.count, 0);
    CHECK_EQUAL(map.capacity, 0);
    CHECK_EQUAL(allocator.live_bytes, 0);
    CHECK_EQUAL(allocator.allocations, allocator.frees);
}

static void test_refused_reserve(void) {
    counting_allocator allocator;
    counting_init(&allocator);
    session_map map = {0};
    CHECK(session_map_reserve(&map, 30, &allocator.api));
    for (uint64_t k = 1; k <= 30; k++)
        session_map_put(&map, k, 1);
    session_map before = map;
    allocator.refuse = 1;
    CHECK(!session_map_reserve(&map, 100, &allocator.api));
    CHECK(map.keys == before.keys && map.capacity == before.capacity && map.count == 30);
    for (uint64_t k = 1; k <= 30; k++)
        CHECK_EQUAL(session_map_get(&map, k), 1u);
    allocator.refuse = 0;
    session_map_free(&map, &allocator.api);
    CHECK_EQUAL(allocator.live_bytes, 0);
}

int main(void) {
    RUN(test_put_get_remove_and_churn);
    RUN(test_remove_value_and_trim);
    RUN(test_refused_reserve);
    TEST_MAIN_END();
}
