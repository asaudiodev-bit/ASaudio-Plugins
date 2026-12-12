#pragma once

#include "../Utils/JSONLoader.h"

#include <array>

namespace summing
{
    /**
        Fuga (crosstalk) L->R y R->L mediante FIR corto.

        El análisis entrega el sangrado broadband y su respuesta espectral.
        El esqueleto usa los coeficientes broadband de 1 tap; la estructura ya
        soporta hasta 64 taps para cuando se derive el FIR completo.
    */
    class CrosstalkFilter
    {
    public:
        static constexpr int maxTaps = CrosstalkConfig::maxTaps;

        void prepare (double /*sampleRate*/) noexcept
        {
            reset();
        }

        void reset() noexcept
        {
            leftHistory.fill (0.0f);
            rightHistory.fill (0.0f);
            writeIndex = 0;
        }

        void setConfig (const CrosstalkConfig& config) noexcept
        {
            numTaps = juce::jlimit (0, maxTaps, config.numTaps);
            leftToRight = config.lToRCoefficients;
            rightToLeft = config.rToLCoefficients;
        }

        /** 0 = sin fuga, 1 = fuga calibrada, >1 = exagerada (control creativo). */
        void setAmount (float newAmount) noexcept
        {
            amount = juce::jlimit (0.0f, 4.0f, newAmount);
        }

        void process (float& left, float& right) noexcept
        {
            leftHistory[static_cast<size_t> (writeIndex)] = left;
            rightHistory[static_cast<size_t> (writeIndex)] = right;

            float leakIntoLeft = 0.0f;
            float leakIntoRight = 0.0f;

            for (int tap = 0; tap < numTaps; ++tap)
            {
                const auto index = static_cast<size_t> ((writeIndex - tap + maxTaps) % maxTaps);
                leakIntoRight += leftToRight[index] * leftHistory[index];
                leakIntoLeft += rightToLeft[index] * rightHistory[index];
            }

            left += leakIntoLeft * amount;
            right += leakIntoRight * amount;

            writeIndex = (writeIndex + 1) % maxTaps;
        }

    private:
        std::array<float, maxTaps> leftHistory {};
        std::array<float, maxTaps> rightHistory {};
        std::array<float, maxTaps> leftToRight {};
        std::array<float, maxTaps> rightToLeft {};
        int numTaps { 0 };
        int writeIndex { 0 };
        float amount { 1.0f };
    };
}
