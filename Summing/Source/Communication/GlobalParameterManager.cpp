#include "GlobalParameterManager.h"

namespace summing
{
    GlobalParameterManager& GlobalParameterManager::getInstance()
    {
        static GlobalParameterManager instance;
        return instance;
    }

    GlobalParameterManager::GlobalParameterManager()
    {
        for (std::uint32_t i = 0; i < queueCapacity; ++i)
            queue[static_cast<size_t>(i)].sequence.store(i, std::memory_order_relaxed);

        for (auto& value : latestValues)
            value.store(0.0f, std::memory_order_relaxed);

        for (auto& flag : hasLatestValue)
            flag.store(false, std::memory_order_relaxed);
    }

    GlobalParameterManager::~GlobalParameterManager()
    {
        stopTimer();
        listeners.clear();
    }

    void GlobalParameterManager::addListener(BusId bus, Listener* listener)
    {
        if (listener == nullptr)
            return;

        const auto maskBefore = BusRegistry::getInstance().getActiveMask();

        {
            const juce::ScopedLock lock(listenerLock);

            const bool alreadyRegistered = std::any_of(listeners.begin(), listeners.end(),
                [listener](const Entry& entry)
                {
                    return entry.listener == listener;
                });

            if (alreadyRegistered)
                return;

            listeners.push_back({ bus, listener });
        }

        BusRegistry::getInstance().add(bus);
        startTimerIfNeeded();

        for (int i = 0; i < numGlobalParams; ++i)
        {
            const auto parameter = static_cast<GlobalParamId>(i);

            // oversampling, meterMode, theme y noiseFloor NO se replican al
            // registrarse: son ajustes de UI y su ultimo valor podria venir de otra
            // sesion o de otro proyecto, imponiendose sobre el estado guardado en
            // esta instancia.
            if (parameter == GlobalParamId::oversampling || parameter == GlobalParamId::meterMode
                || parameter == GlobalParamId::theme || parameter == GlobalParamId::noiseFloor)
                continue;

            float value = 0.0f;

            if (getLatestValue(parameter, value))
                listener->globalParameterChanged(parameter, value);
        }

        const auto maskAfter = BusRegistry::getInstance().getActiveMask();

        if (maskAfter != maskBefore)
        {
            lastActiveBusMask = maskAfter;
            listener->activeBusesChanged(maskAfter);
        }
    }

    void GlobalParameterManager::removeListener(Listener* listener)
    {
        if (listener == nullptr)
            return;

        {
            const juce::ScopedLock lock(listenerLock);

            for (auto it = listeners.begin(); it != listeners.end();)
            {
                if (it->listener == listener)
                {
                    BusRegistry::getInstance().remove(it->bus);
                    it = listeners.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        lastActiveBusMask = BusRegistry::getInstance().getActiveMask();
        stopTimerIfIdle();
    }

    void GlobalParameterManager::notifyChange(BusId sourceBus, GlobalParamId parameter, float value) noexcept
    {
        const auto parameterIndex = static_cast<size_t> (parameter);

        if (parameterIndex >= latestValues.size())
            return;

        // El último valor global queda disponible para instancias que se creen después.
        latestValues[parameterIndex].store(value, std::memory_order_release);
        hasLatestValue[parameterIndex].store(true, std::memory_order_release);

        auto position = writePosition.load(std::memory_order_relaxed);

        for (;;)
        {
            auto& slot = queue[position % queueCapacity];
            const auto sequence = slot.sequence.load(std::memory_order_acquire);
            const auto difference = static_cast<std::int32_t> (sequence - position);

            if (difference == 0)
            {
                if (writePosition.compare_exchange_weak(position, position + 1,
                    std::memory_order_acq_rel,
                    std::memory_order_relaxed))
                {
                    slot.sourceBus = sourceBus;
                    slot.parameter = parameter;
                    slot.value = value;
                    slot.sequence.store(position + 1, std::memory_order_release);
                    return;
                }
            }
            else if (difference < 0)
            {
                // Cola llena: se descarta la notificación. El valor más reciente
                // sigue disponible en latestValues para el próximo cambio.
                return;
            }
            else
            {
                position = writePosition.load(std::memory_order_acquire);
            }
        }
    }

    bool GlobalParameterManager::getLatestValue(GlobalParamId parameter, float& valueOut) const noexcept
    {
        const auto index = static_cast<size_t> (parameter);

        if (index >= latestValues.size())
            return false;

        if (!hasLatestValue[index].load(std::memory_order_acquire))
            return false;

        valueOut = latestValues[index].load(std::memory_order_acquire);
        return true;
    }

    void GlobalParameterManager::broadcastActiveBuses()
    {
        const auto mask = BusRegistry::getInstance().getActiveMask();

        if (mask == lastActiveBusMask)
            return;

        lastActiveBusMask = mask;

        std::vector<Listener*> snapshot;

        {
            const juce::ScopedLock lock(listenerLock);
            snapshot.reserve(listeners.size());

            for (const auto& entry : listeners)
                snapshot.push_back(entry.listener);
        }

        for (auto* listener : snapshot)
            if (listener != nullptr)
                listener->activeBusesChanged(mask);
    }

    void GlobalParameterManager::timerCallback()
    {
        auto read = readPosition.load(std::memory_order_relaxed);
        const auto write = writePosition.load(std::memory_order_acquire);

        while (read != write)
        {
            auto& slot = queue[read % queueCapacity];

            if (slot.sequence.load(std::memory_order_acquire) != read + 1)
                break;

            Notification copy;
            copy.sourceBus = slot.sourceBus;
            copy.parameter = slot.parameter;
            copy.value = slot.value;

            dispatch(copy);

            slot.sequence.store(read + queueCapacity, std::memory_order_release);
            ++read;
        }

        readPosition.store(read, std::memory_order_release);

        broadcastActiveBuses();
    }

    void GlobalParameterManager::dispatch(const Notification& notification)
    {
        // El listener se invoca fuera del lock para no bloquear si reentra.
        std::vector<Entry> snapshot;

        {
            const juce::ScopedLock lock(listenerLock);
            snapshot = listeners;
        }

        for (const auto& entry : snapshot)
            if (entry.listener != nullptr && entry.bus != notification.sourceBus)
                entry.listener->globalParameterChanged(notification.parameter, notification.value);
    }

    void GlobalParameterManager::startTimerIfNeeded()
    {
        if (!isTimerRunning())
            startTimerHz(30);
    }

    void GlobalParameterManager::stopTimerIfIdle()
    {
        const juce::ScopedLock lock(listenerLock);

        if (listeners.empty() && isTimerRunning())
            stopTimer();
    }
}