/*
    Filters.h - filtros de un polo y utilidades del proyecto Chimirriqui.

    Implementacion propia y minima (sin dependencias de JUCE) para que el DSP
    sea facil de seguir y de depurar paso a paso.
*/

#pragma once

#include <cmath>

namespace chimirriqui
{

constexpr float kPi = 3.14159265358979323846f;

inline float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db * 0.05f);
}

inline float gainToDb (float gain) noexcept
{
    return 20.0f * std::log10 (std::fmax (gain, 1.0e-9f));
}

/** Paso bajo de un polo (6 dB/oct). */
struct OnePoleLowpass
{
    void setCutoff (float cutoffHz, double sampleRate) noexcept
    {
        const auto c = std::exp (-2.0f * kPi * cutoffHz / (float) sampleRate);
        a = 1.0f - c;
    }

    float process (float x) noexcept
    {
        z += a * (x - z);
        return z;
    }

    void reset() noexcept { z = 0.0f; }

private:
    float z = 0.0f;
    float a = 1.0f;
};

/** Paso alto de un polo (6 dB/oct). */
struct OnePoleHighpass
{
    void setCutoff (float cutoffHz, double sampleRate) noexcept
    {
        const auto c = std::exp (-2.0f * kPi * cutoffHz / (float) sampleRate);
        a = 1.0f - c;
    }

    float process (float x) noexcept
    {
        z += a * (x - z);
        return x - z;
    }

    void reset() noexcept { z = 0.0f; }

private:
    float z = 0.0f;
    float a = 1.0f;
};

/** Paso alto de dos polos en cascada (12 dB/oct) para el control Low Cut.
    En 20 Hz (valor minimo) el filtro se desactiva completamente (bypass). */
struct LowCutFilter
{
    void prepare (double sampleRate) noexcept
    {
        sr = sampleRate;
        reset();
    }

    void setCutoff (float cutoffHz) noexcept
    {
        // En 20 Hz el filtro esta apagado, pero se sigue procesando a 20 Hz
        // para mantener el estado caliente y que el encendido no haga clic.
        bypass = cutoffHz <= 20.0f;
        const auto fc = bypass ? 20.0f : cutoffHz;
        first.setCutoff (fc, sr);
        second.setCutoff (fc, sr);
    }

    float process (float x) noexcept
    {
        const auto filtered = second.process (first.process (x));
        return bypass ? x : filtered;
    }

    void reset() noexcept
    {
        first.reset();
        second.reset();
    }

private:
    OnePoleHighpass first, second;
    double sr = 48000.0;
    bool bypass = false;
};

/** Eliminador de continua (DC blocker) posterior al waveshaper. */
struct DcBlocker
{
    void setCutoff (float cutoffHz, double sampleRate) noexcept
    {
        r = std::exp (-2.0f * kPi * cutoffHz / (float) sampleRate);
    }

    float process (float x) noexcept
    {
        const auto y = x - x1 + r * y1;
        x1 = x;
        y1 = y;
        return y;
    }

    void reset() noexcept { x1 = 0.0f; y1 = 0.0f; }

private:
    float x1 = 0.0f, y1 = 0.0f;
    float r = 0.9995f;
};

/** Eliminador de continua de dos polos (12 dB/oct).
    Dos bloqueadores de un polo en cascada: deja mucho menos residuo de DC que
    uno solo con el mismo corte, y sigue sin aportar latencia. */
struct DcBlocker2
{
    void setCutoff (float cutoffHz, double sampleRate) noexcept
    {
        first.setCutoff (cutoffHz, sampleRate);
        second.setCutoff (cutoffHz, sampleRate);
    }

    float process (float x) noexcept
    {
        return second.process (first.process (x));
    }

    void reset() noexcept
    {
        first.reset();
        second.reset();
    }

private:
    DcBlocker first, second;
};

/**
    Ecualizador "tilt": separa la señal en graves/agudos con un paso bajo y
    aplica ganancias opuestas. toneDb > 0 aclara, toneDb < 0 oscurece.
*/
struct TiltFilter
{
    void prepare (double sampleRate) noexcept
    {
        split.setCutoff (700.0f, sampleRate);
        reset();
    }

    void setTilt (float toneDb) noexcept
    {
        lowGain = dbToGain (-0.5f * toneDb);
        highGain = dbToGain (0.5f * toneDb);
    }

    float process (float x) noexcept
    {
        const auto low = split.process (x);
        const auto high = x - low;
        return low * lowGain + high * highGain;
    }

    void reset() noexcept { split.reset(); }

private:
    OnePoleLowpass split;
    float lowGain = 1.0f, highGain = 1.0f;
};

} // namespace chimirriqui
