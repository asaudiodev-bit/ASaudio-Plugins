#pragma once

#include "../Utils/JSONLoader.h"
#include "BiquadFilter.h"

#include <array>
#include <cmath>

namespace summing
{
    /**
        Correccion del desajuste de canales medido en el original.

        POR QUE EXISTE ESTA ETAPA: el original no trata igual L y R. Cada canal
        tiene su propia respuesta (hasta 1,1 dB de diferencia en medios y mas en
        los extremos) y ademas hay una diferencia de FASE L/R en graves que se
        manifiesta como fuga M->S (una senal mono aparece con un poco de side).
        El EQ del perfil es identico en los dos canales, asi que esta correccion
        se aplica DESPUES, como etapa propia.

        POR QUE AL FINAL (tras el DC blocker, antes del OUTPUT):
        - No altera el nivel de entrada del waveshaper, asi que no cambia la
          calibracion del DRIVE ni de los armonicos.
        - Es lineal, asi que no le afecta el oversampling ni el orden de las
          etapas no lineales.
        - El knob OUTPUT queda al final y sigue controlando el nivel absoluto.

        Las bandas usan BiquadFilter (estado y cuentas en double). El allpass de
        1-10 Hz de la diferencia de fase NO puede pasar por el clamp de 20 Hz de
        la cadena del perfil, por eso aqui se usa setAllPass, que no lo aplica.

        El config se guarda y los coeficientes se recalculan en prepare(): si
        loadProfile() se llama antes de prepareToPlay(), la correccion sigue
        afinada a la frecuencia de muestreo definitiva.
    */
    class ChannelMatch
    {
    public:
        void prepare (double sampleRate)
        {
            currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;

            left.prepare (currentSampleRate);
            right.prepare (currentSampleRate);
        }

        void reset() noexcept
        {
            left.reset();
            right.reset();
        }

        void setConfig (const ChannelMatchConfig& config)
        {
            left.setConfig (config.left);
            right.setConfig (config.right);
            enabled = config.valid && (left.isActive() || right.isActive());
        }

        bool isActive() const noexcept { return enabled; }

        void process (float* leftChannel, float* rightChannel, int numSamples) noexcept
        {
            if (! enabled)
                return;

            if (left.isActive())
            {
                for (int i = 0; i < numSamples; ++i)
                    leftChannel[i] = left.processSample (leftChannel[i]);
            }

            if (right.isActive())
            {
                for (int i = 0; i < numSamples; ++i)
                    rightChannel[i] = right.processSample (rightChannel[i]);
            }
        }

    private:
        struct Channel
        {
            void prepare (double sampleRate)
            {
                currentSampleRate = sampleRate;

                for (auto& filter : filters)
                    filter.prepare (currentSampleRate);

                apply();
            }

            void reset() noexcept
            {
                for (auto& filter : filters)
                    filter.reset();
            }

            void setConfig (const ChannelMatchChannelConfig& config)
            {
                gainDb = config.gainDb;
                numBands = juce::jlimit (0, static_cast<int> (bands.size()), config.numBands);

                for (int i = 0; i < numBands; ++i)
                    bands[static_cast<size_t> (i)] = config.bands[static_cast<size_t> (i)];

                apply();
            }

            bool isActive() const noexcept
            {
                return numBands > 0 || std::abs (gainDb) > 1.0e-3f;
            }

            float processSample (float input) noexcept
            {
                auto sample = input * gain;

                for (int i = 0; i < numBands; ++i)
                    sample = filters[static_cast<size_t> (i)].processSample (sample);

                return sample;
            }

        private:
            void apply()
            {
                gain = std::pow (10.0f, gainDb / 20.0f);

                for (int i = 0; i < numBands; ++i)
                {
                    const auto& band = bands[static_cast<size_t> (i)];
                    auto& filter = filters[static_cast<size_t> (i)];
                    filter.prepare (currentSampleRate);

                    if (band.type.equalsIgnoreCase ("lowshelf"))
                        filter.setLowShelf (band.frequencyHz, band.q, band.gainDb);
                    else if (band.type.equalsIgnoreCase ("highshelf"))
                        filter.setHighShelf (band.frequencyHz, band.q, band.gainDb);
                    else if (band.type.equalsIgnoreCase ("allpass"))
                        filter.setAllPass (band.frequencyHz, band.q);
                    else
                        filter.setPeaking (band.frequencyHz, band.q, band.gainDb);
                }
            }

            std::array<BiquadFilter, ChannelMatchChannelConfig::maxBands> filters;
            std::array<BiquadBandConfig, ChannelMatchChannelConfig::maxBands> bands;
            double currentSampleRate { 48000.0 };
            float gainDb { 0.0f };
            float gain { 1.0f };
            int numBands { 0 };
        };

        Channel left;
        Channel right;
        double currentSampleRate { 48000.0 };
        bool enabled { false };
    };
}
