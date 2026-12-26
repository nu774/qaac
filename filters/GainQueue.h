#ifndef GAIN_QUEUE_H
#define GAIN_QUEUE_H

#include <algorithm>
#include <cstddef>
#include <deque>
#include <mutex>
#include <stdint.h>

/*
 * Per-sample gain (in dB) handed over from Compressor to the encoder side.
 * With --threading, they run on different threads.
 */
class GainQueue {
    std::mutex m_mutex;
    std::deque<float> m_gains;
    int64_t m_position; /* sample position of m_gains.front() */
public:
    GainQueue(): m_position(0) {}

    void push(const float *gains, size_t count)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_gains.insert(m_gains.end(), gains, gains + count);
    }
    /*
     * Returns average over [begin, end), and discards gains before begin.
     * begin must not decrease between calls.
     * The first/last gain is held outside of the signal.
     */
    double average(int64_t begin, int64_t end)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        while (m_gains.size() > 1 && m_position < begin) {
            m_gains.pop_front();
            ++m_position;
        }
        if (m_gains.empty())
            return 0.0;
        int64_t last = m_position + static_cast<int64_t>(m_gains.size());
        end = std::min(end, last);
        if (end <= m_position)
            return m_gains.front();
        size_t count = static_cast<size_t>(end - m_position);
        double sum = 0.0;
        for (size_t i = 0; i < count; ++i)
            sum += m_gains[i];
        return sum / count;
    }
};

#endif
