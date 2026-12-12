#pragma once

#include "ParameterLink.h"

#include <array>
#include <atomic>

namespace summing
{
    /**
        Registro de buses activos.

        El audio thread solo lee `getActiveMask()` (atómico, sin locks).
        La escritura ocurre en el hilo de mensajes al registrar/quitar instancias.
    */
    class BusRegistry
    {
    public:
        static BusRegistry& getInstance() noexcept
        {
            static BusRegistry instance;
            return instance;
        }

        void add (BusId bus) noexcept
        {
            const auto index = static_cast<size_t> (bus);

            if (index < counts.size())
                counts[index].fetch_add (1, std::memory_order_acq_rel);
        }

        void remove (BusId bus) noexcept
        {
            const auto index = static_cast<size_t> (bus);

            if (index < counts.size())
            {
                auto& counter = counts[index];
                int current = counter.load (std::memory_order_acquire);

                while (current > 0 && ! counter.compare_exchange_weak (current, current - 1,
                                                                       std::memory_order_acq_rel,
                                                                       std::memory_order_acquire))
                {
                }
            }
        }

        bool isActive (BusId bus) const noexcept
        {
            return getActiveCount (bus) > 0;
        }

        int getActiveCount (BusId bus) const noexcept
        {
            const auto index = static_cast<size_t> (bus);

            if (index < counts.size())
                return counts[index].load (std::memory_order_acquire);

            return 0;
        }

        std::uint32_t getActiveMask() const noexcept
        {
            std::uint32_t mask = 0;

            for (int i = 0; i < numBuses; ++i)
                if (getActiveCount (static_cast<BusId> (i)) > 0)
                    mask |= (1u << static_cast<unsigned int> (i));

            return mask;
        }

        void clear() noexcept
        {
            for (auto& counter : counts)
                counter.store (0, std::memory_order_release);
        }

    private:
        BusRegistry() = default;

        std::array<std::atomic<int>, static_cast<size_t> (numBuses)> counts {};
    };
}
