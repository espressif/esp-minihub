// SPDX-FileCopyrightText: 2026 MiniHub Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

// A remounted Store needs the whole unused tail hidden once. On a retained
// screen only rows that were visible can need hiding.
inline int store_previous_rows(bool retained, int previous, int capacity)
{
    return retained ? std::min(previous, capacity) : capacity;
}

struct LcdWarmQueue {
    static constexpr size_t limit = 6;
    static constexpr int first_ms = 1000;
    static constexpr int gap_ms = 100;
    static constexpr int retry_ms = 1000;
    static constexpr uint32_t resume_ms = 2000;
    size_t next = 0;
    uint32_t cards_tick = 0;

    int wait_ms(uint32_t since_cards_ms, uint32_t idle_ms, size_t psram_free) const
    {
        // standby_init() reports activity during boot. Only input after the
        // cards appeared should extend the initial one-second grace period.
        if (idle_ms < since_cards_ms && idle_ms < resume_ms) {
            return resume_ms - idle_ms;
        }
        return psram_free < 3 * 1024 * 1024 ? retry_ms : 0;
    }
};
