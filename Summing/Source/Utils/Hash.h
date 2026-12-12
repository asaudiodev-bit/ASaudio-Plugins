#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>

namespace summing::hash
{
    /** FNV-1a de 32 bits. Determinista y sin asignaciones de memoria. */
    inline std::uint32_t fnv1a (const char* text) noexcept
    {
        std::uint32_t value = 2166136261u;

        if (text != nullptr)
        {
            while (*text != 0)
            {
                value ^= static_cast<std::uint8_t> (*text++);
                value *= 16777619u;
            }
        }

        return value;
    }

    inline std::uint32_t forString (const juce::String& text) noexcept
    {
        return fnv1a (text.toRawUTF8());
    }

    /** Devuelve un valor pseudoaleatorio estable en [0, 1). */
    inline float unitFloat (std::uint32_t seed, int index = 0) noexcept
    {
        std::uint32_t x = seed + 0x9e3779b9u * static_cast<std::uint32_t> (index + 1);
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;

        return static_cast<float> (x & 0x00ffffffu) / static_cast<float> (0x01000000u);
    }

    /** Variación bipolar estable en [-amount, +amount]. */
    inline float bipolar (std::uint32_t seed, int index, float amount) noexcept
    {
        return (unitFloat (seed, index) * 2.0f - 1.0f) * amount;
    }
}
