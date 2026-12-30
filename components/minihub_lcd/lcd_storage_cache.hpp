// SPDX-FileCopyrightText: 2026 MiniHub Contributors
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

// Only publish() runs off the UI thread. A probe owns the mailbox until
// consume() takes its result, including when the user leaves the system page.
class LcdStorageCache {
public:
    struct Usage {
        std::size_t total = 0;
        std::size_t used = 0;
        bool valid = false;
    };
    struct Snapshot {
        Usage storage;
        Usage modstore;
    };

    Snapshot values{};

    // Visiting System requests a sample. Repeated data refreshes must neither
    // postpone it nor start another one. The probe starts on the next poll so
    // the values replace the placeholder as soon as the sample completes.
    void request(std::int64_t now_us) { request_impl(now_us, false); }

    // Boot prewarm runs the same probe before the first System visit, so the
    // slow LittleFS walk is already cached when the user opens the page. A
    // background request is not cancelled when another screen is active.
    void prewarm(std::int64_t now_us) { request_impl(now_us, true); }

    bool waiting() const { return due_us_ != 0; }
    bool background() const { return background_; }

    void cancel_request()
    {
        due_us_ = 0;
        background_ = false;
    }

    bool begin(std::int64_t now_us)
    {
        if (pending_ || now_us < retry_at_us_) {
            return false;
        }
        cancel_request();
        pending_ = true;
        return true;
    }

    void publish(Snapshot result, std::int64_t completed_us)
    {
        mailbox_ = result;
        completed_us_ = completed_us;
        ready_.store(true, std::memory_order_release);
    }

    bool consume()
    {
        if (!pending_ || !ready_.load(std::memory_order_acquire)) {
            return false;
        }
        if (mailbox_.storage.valid) {
            values.storage = mailbox_.storage;
        }
        if (mailbox_.modstore.valid) {
            values.modstore = mailbox_.modstore;
        }
        retry_at_us_ = completed_us_ + 10'000'000;
        ready_.store(false, std::memory_order_relaxed);
        pending_ = false;
        return true;
    }

    bool pending() const { return pending_; }

private:
    void request_impl(std::int64_t now_us, bool background)
    {
        if (!pending_ && !waiting() && now_us >= retry_at_us_) {
            due_us_ = now_us;
            background_ = background;
        }
    }

    std::int64_t due_us_ = 0;
    bool background_ = false;
    bool pending_ = false;
    std::int64_t retry_at_us_ = 0;
    std::atomic<bool> ready_{false};
    Snapshot mailbox_{};
    std::int64_t completed_us_ = 0;
};
