#pragma once

#include "../Utils/JSONLoader.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>

namespace summing
{
    /**
        Procesamiento estéreo M/S: ancho, ganancia de side y fugas M<->S
        calibradas desde stereo_BusX.json.
    */
    class StereoProcessor
    {
    public:
        void prepare (double sampleRate)
        {
            sideGain.reset (sampleRate, 0.02);
            sideGain.setCurrentAndTargetValue (1.0f);
            midToSideLeak = 0.0f;
            sideToMidLeak = 0.0f;
        }

        /** Cambia SOLO la tasa del suavizado, sin tocar la calibracion.

            Necesario cuando la etapa pasa a correr dentro de la region
            sobremuestreada: la rampa tiene que durar los mismos milisegundos a
            la tasa nueva (fs base * factor). Usar prepare() en ese momento
            borraria setConfig() y el ancho. */
        void setProcessingSampleRate (double sampleRate) noexcept
        {
            const auto target = sideGain.getTargetValue();

            sideGain.reset (sampleRate, 0.02);
            sideGain.setCurrentAndTargetValue (target);
        }

        void reset() noexcept
        {
            sideGain.setCurrentAndTargetValue (sideGain.getTargetValue());
        }

        void setConfig (const StereoConfig& config) noexcept
        {
            midToSideLeak = std::pow (10.0f, config.midToSideLeakDb / 20.0f);
            sideToMidLeak = std::pow (10.0f, config.sideToMidLeakDb / 20.0f);
        }

        void setWidth (float width) noexcept
        {
            sideGain.setTargetValue (juce::jlimit (0.0f, 2.0f, width));
        }

        void process (float& left, float& right) noexcept
        {
            const auto mid = (left + right) * 0.5f;
            const auto side = (left - right) * 0.5f;

            const auto processedMid = mid + side * midToSideLeak;
            const auto processedSide = side * sideGain.getNextValue() + mid * sideToMidLeak;

            left = processedMid + processedSide;
            right = processedMid - processedSide;
        }

    private:
        juce::SmoothedValue<float> sideGain { 1.0f };
        float midToSideLeak { 0.0f };
        float sideToMidLeak { 0.0f };
    };
}
