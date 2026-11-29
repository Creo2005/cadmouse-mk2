#include "core_mailbox.h"

namespace CoreMailbox {
    namespace {

        volatile uint32_t g_raw_sequence = 0;
        volatile uint32_t g_raw_consumed = 0; // last raw sequence Core 1 took
        volatile uint32_t g_filtered_sequence = 0;
        volatile uint32_t g_core1_sleeping = 0;
        volatile uint32_t g_filter_reset_requests = 0;
        volatile RawSensorData g_raw_data = {};
        volatile FilteredData g_filtered_data = {};

        template<size_t Size>
        void copyToVolatile(volatile float (&destination)[Size], const float (&source)[Size])
        {
            for (size_t index = 0; index < Size; ++index) {
                destination[index] = source[index];
            }
        }

        template<size_t Size>
        void copyFromVolatile(float (&destination)[Size], const volatile float (&source)[Size])
        {
            for (size_t index = 0; index < Size; ++index) {
                destination[index] = source[index];
            }
        }

    } // namespace

    void setCore1Sleeping(bool sleeping)
    {
        g_core1_sleeping = sleeping ? 1u : 0u;
        __dmb();
        __sev(); // wake Core 1 if it waits in waitForWork()
    }

    bool core1Sleeping()
    {
        return g_core1_sleeping != 0u;
    }

    void requestFilterReset()
    {
        // Single writer (Core 0): a counter avoids a read-modify-write race with Core 1
        __dmb();
        g_filter_reset_requests = g_filter_reset_requests + 1u;
        __dmb();
        __sev();
    }

    bool consumeFilterResetRequest()
    {
        // Single reader (Core 1) keeps track of the last handled request
        static uint32_t handled_requests = 0;
        const uint32_t requests = g_filter_reset_requests;
        __dmb();
        if (requests == handled_requests) {
            return false;
        }
        handled_requests = requests;
        return true;
    }

    void publishRaw(const float (&values)[9], uint32_t timestamp_us)
    {
        const uint32_t sequence = g_raw_sequence;
        g_raw_sequence = sequence + 1u;
        __dmb();

        copyToVolatile(g_raw_data.values, values);
        g_raw_data.timestamp_us = timestamp_us;

        __dmb();
        g_raw_sequence = sequence + 2u;
        __sev(); // wake Core 1 (waitForWork)
    }

    bool consumeRaw(uint32_t& last_sequence, RawSensorData& data)
    {
        uint32_t first_sequence = 0;
        uint32_t second_sequence = 0;

        do {
            first_sequence = g_raw_sequence;
            if (first_sequence & 1u) {
                continue;
            }

            __dmb();
            copyFromVolatile(data.values, g_raw_data.values);
            data.timestamp_us = g_raw_data.timestamp_us;
            __dmb();

            second_sequence = g_raw_sequence;
        } while (first_sequence != second_sequence || (second_sequence & 1u));

        if (second_sequence == 0 || second_sequence == last_sequence) {
            return false;
        }

        last_sequence = second_sequence;
        g_raw_consumed = second_sequence;
        return true;
    }

    bool core1Responsive(uint32_t now_ms, uint32_t stall_ms)
    {
        // Healthy while Core 1 keeps taking samples (it may always be one behind at 1 kHz)
        // or has nothing to do. Stalled = a sample waits and Core 1 made no progress.
        static uint32_t backlog_since_ms = 0; // 0 = no stall in progress
        static uint32_t last_consumed = 0;
        const uint32_t published = g_raw_sequence;
        const uint32_t consumed = g_raw_consumed;
        if (g_core1_sleeping != 0u || (published & 1u) || published == consumed || consumed != last_consumed) {
            last_consumed = consumed;
            backlog_since_ms = 0;
            return true;
        }
        if (backlog_since_ms == 0) {
            backlog_since_ms = now_ms | 1u;
            return true;
        }
        return now_ms - backlog_since_ms < stall_ms;
    }

    void waitForWork()
    {
        // WFE returns at once if an event (SEV from Core 0) arrived since the last call,
        // so a sample published just before this is never missed.
        __wfe();
    }

    void publishFiltered(const float (&state)[12], float dt)
    {
        const uint32_t sequence = g_filtered_sequence;
        g_filtered_sequence = sequence + 1u;
        __dmb();

        copyToVolatile(g_filtered_data.state, state);
        g_filtered_data.dt = dt;

        __dmb();
        g_filtered_sequence = sequence + 2u;
    }

    bool consumeFiltered(uint32_t& last_sequence, FilteredData& data)
    {
        uint32_t first_sequence = 0;
        uint32_t second_sequence = 0;

        do {
            first_sequence = g_filtered_sequence;
            if (first_sequence & 1u) {
                continue;
            }

            __dmb();
            copyFromVolatile(data.state, g_filtered_data.state);
            data.dt = g_filtered_data.dt;
            __dmb();

            second_sequence = g_filtered_sequence;
        } while (first_sequence != second_sequence || (second_sequence & 1u));

        if (second_sequence == 0 || second_sequence == last_sequence) {
            return false;
        }

        last_sequence = second_sequence;
        return true;
    }

} // namespace CoreMailbox