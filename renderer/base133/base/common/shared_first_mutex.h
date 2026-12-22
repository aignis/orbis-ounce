// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace Common {

// Like std::shared_mutex, but reader has priority over writer.
class SharedFirstMutex {
public:
    void lock() {
        std::unique_lock<std::mutex> lock(mtx);
        const auto ready = [this]() { return !writer_active && reader_count() == 0; };
#ifdef T8_SFM_WAITERS
        if (!ready()) {
            Waiter waiter(readers);
            cv.wait(lock, ready);
        }
#else
        cv.wait(lock, ready);
#endif
        writer_active = true;
    }

    bool try_lock() {
        std::lock_guard<std::mutex> lock(mtx);
        if (writer_active || reader_count() > 0) {
            return false;
        }
        writer_active = true;
        return true;
    }

    template <typename Clock, typename Duration>
    bool try_lock_until(const std::chrono::time_point<Clock, Duration>& abs_time) {
        std::unique_lock<std::mutex> lock(mtx);
        const auto ready = [this]() { return !writer_active && reader_count() == 0; };
#ifdef T8_SFM_WAITERS
        if (!ready()) {
            Waiter waiter(readers);
            if (!cv.wait_until(lock, abs_time, ready)) {
                return false;
            }
        }
#else
        if (!cv.wait_until(lock, abs_time, ready)) {
            return false;
        }
#endif
        writer_active = true;
        return true;
    }

    void unlock() {
        std::lock_guard<std::mutex> lock(mtx);
        writer_active = false;
#ifdef T8_SFM_WAITERS
        if (readers >= WaiterIncrement) {
            cv.notify_all();
        }
#else
        cv.notify_all();
#endif
    }

    void lock_shared() {
        std::unique_lock<std::mutex> lock(mtx);
#ifdef T8_SFM_WAITERS
        if (writer_active) {
            Waiter waiter(readers);
            cv.wait(lock, [this]() { return !writer_active; });
        }
#else
        cv.wait(lock, [this]() { return !writer_active; });
#endif
        ++readers;
    }

    bool try_lock_shared() {
        std::lock_guard<std::mutex> lock(mtx);
        if (writer_active) {
            return false;
        }
        ++readers;
        return true;
    }

    template <typename Clock, typename Duration>
    bool try_lock_shared_until(const std::chrono::time_point<Clock, Duration>& abs_time) {
        std::unique_lock<std::mutex> lock(mtx);
#ifdef T8_SFM_WAITERS
        if (writer_active) {
            Waiter waiter(readers);
            if (!cv.wait_until(lock, abs_time, [this]() { return !writer_active; })) {
                return false;
            }
        }
#else
        if (!cv.wait_until(lock, abs_time, [this]() { return !writer_active; })) {
            return false;
        }
#endif
        ++readers;
        return true;
    }

    void unlock_shared() {
        std::lock_guard<std::mutex> lock(mtx);
        --readers;
#ifdef T8_SFM_WAITERS
        if (readers >= WaiterIncrement && reader_count() == 0) {
#else
        if (readers == 0) {
#endif
            cv.notify_all();
        }
    }

private:
#ifdef T8_SFM_WAITERS
    // Both counts are protected by mtx. Waiters occupy bits 16 through 30.
    static constexpr int WaiterIncrement = 0x10000;

    struct Waiter {
        explicit Waiter(int& state) : readers(state) {
            readers += WaiterIncrement;
        }
        ~Waiter() {
            readers -= WaiterIncrement;
        }

        int& readers;
    };
#endif

    int reader_count() const {
#ifdef T8_SFM_WAITERS
        return readers & 0xFFFF;
#else
        return readers;
#endif
    }

    std::mutex mtx;
    std::condition_variable cv;
    int readers = 0;
    bool writer_active = false;
};

} // namespace Common
