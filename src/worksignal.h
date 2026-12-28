/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSLICE_WORKSIGNAL_H
#define CSLICE_WORKSIGNAL_H

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace CSlice {

// Lets one thread sleep until another thread has finished something it may be waiting for.
class WorkSignal {
public:
    void notify()
    {
        {
            std::lock_guard lock(m_mutex);
            m_notified = true;
        }
        m_condition.notify_one();
    }

    // Returns at once when notify() was called since the last wait, otherwise when it is called
    // or after the timeout.
    void wait(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        m_condition.wait_for(lock, timeout, [this]() { return m_notified; });
        m_notified = false;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_notified = false;
};

} // namespace CSlice

#endif // CSLICE_WORKSIGNAL_H
