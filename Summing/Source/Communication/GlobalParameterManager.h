#pragma once

#include "BusRegistry.h"
#include "ParameterLink.h"

#include <juce_events/juce_events.h>

#include <array>
#include <atomic>
#include <vector>

namespace summing
{
    /**
        Gestor global de parámetros compartidos entre todas las instancias del plugin.

        Reglas de tiempo real:
        - notifyChange() se puede llamar desde el audio thread: NO toma locks y solo
          escribe en una cola MPSC sin bloqueo (bounded, descarta si está llena).
        - El registro de listeners y el despacho corren en el hilo de mensajes.
        - El Timer consume la cola y notifica a las demás instancias.
    */
    class GlobalParameterManager : private juce::Timer
    {
    public:
        class Listener
        {
        public:
            virtual ~Listener() = default;

            virtual void globalParameterChanged (GlobalParamId parameter, float value) = 0;
            virtual void activeBusesChanged (std::uint32_t /*mask*/) {}
        };

        static GlobalParameterManager& getInstance();

        /** Se llama en el constructor del procesador (hilo de mensajes). */
        void addListener (BusId bus, Listener* listener);
        void removeListener (Listener* listener);

        /** Seguro para el audio thread. */
        void notifyChange (BusId sourceBus, GlobalParamId parameter, float value) noexcept;

        /** Último valor global conocido; false si todavía no hubo cambios. */
        bool getLatestValue (GlobalParamId parameter, float& valueOut) const noexcept;

        void broadcastActiveBuses();

        static constexpr std::uint32_t queueCapacity = 512;

    private:
        GlobalParameterManager();
        ~GlobalParameterManager() override;

        struct Notification
        {
            std::atomic<std::uint32_t> sequence { 0 };
            BusId sourceBus { BusId::busA };
            GlobalParamId parameter { GlobalParamId::drive };
            float value { 0.0f };
        };

        struct Entry
        {
            BusId bus { BusId::busA };
            Listener* listener { nullptr };
        };

        void timerCallback() override;
        void dispatch (const Notification& notification);
        void startTimerIfNeeded();
        void stopTimerIfIdle();

        std::array<Notification, queueCapacity> queue;
        std::atomic<std::uint32_t> writePosition { 0 };
        std::atomic<std::uint32_t> readPosition { 0 };

        std::array<std::atomic<float>, static_cast<size_t> (numGlobalParams)> latestValues;
        std::array<std::atomic<bool>, static_cast<size_t> (numGlobalParams)> hasLatestValue;

        juce::CriticalSection listenerLock;
        std::vector<Entry> listeners;
        std::uint32_t lastActiveBusMask = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlobalParameterManager)
    };
}
