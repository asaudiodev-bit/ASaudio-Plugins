#pragma once

#include "../Utils/JSONLoader.h"

#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>

namespace summing
{
    /** Coeficientes (b0,b1,b2,a0,a1,a2) de un band del perfil medido.
        Se usa para afinar la cadena y para medir su respuesta: asi la curva
        que se aplica y la que se usa para normalizar el nivel son la misma. */
    inline std::array<float, 6> makeBandCoefficients (const BiquadBandConfig& band,
                                                      float gainDb,
                                                      double sampleRate) noexcept
    {
        const auto fs = sampleRate > 0.0 ? sampleRate : 48000.0;
        const auto frequencyHz = juce::jlimit (20.0f, static_cast<float> (fs * 0.49), band.frequencyHz);
        const auto q = juce::jmax (0.05f, band.q);
        const auto gain = std::pow (10.0f, gainDb / 20.0f);

        if (band.type.equalsIgnoreCase ("lowshelf"))
            return juce::dsp::IIR::ArrayCoefficients<float>::makeLowShelf (fs, frequencyHz, q, gain);

        if (band.type.equalsIgnoreCase ("highshelf"))
            return juce::dsp::IIR::ArrayCoefficients<float>::makeHighShelf (fs, frequencyHz, q, gain);

        if (band.type.equalsIgnoreCase ("lowpass"))
            return juce::dsp::IIR::ArrayCoefficients<float>::makeLowPass (fs, frequencyHz, q);

        if (band.type.equalsIgnoreCase ("highpass"))
            return juce::dsp::IIR::ArrayCoefficients<float>::makeHighPass (fs, frequencyHz, q);

        if (band.type.equalsIgnoreCase ("allpass"))
        {
            // RBJ allpass de 2do orden (unidad de ganancia, solo fase).
            // H(z) = (1 - alpha) - 2*cos(w0)*z^-1 + (1 + alpha)*z^-2
            //      -----------------------------------------------------------
            //      (1 + alpha) - 2*cos(w0)*z^-1 + (1 - alpha)*z^-2
            const auto w0 = 2.0 * juce::MathConstants<double>::pi * frequencyHz / fs;
            const auto alpha = std::sin (w0) / (2.0 * q);
            const auto cw = std::cos (w0);
            const auto c0 = 1.0f - static_cast<float> (alpha);
            const auto c1 = -2.0f * static_cast<float> (cw);
            const auto c2 = 1.0f + static_cast<float> (alpha);
            const auto ca0 = 1.0f + static_cast<float> (alpha);
            const auto ca1 = -2.0f * static_cast<float> (cw);
            const auto ca2 = 1.0f - static_cast<float> (alpha);
            return std::array<float, 6> { c0, c1, c2, ca0, ca1, ca2 };
        }

        return juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter (fs, frequencyHz, q, gain);
    }

    /** Magnitud (dB) de un biquad en una frecuencia concreta. */
    inline float biquadMagnitudeDb (const std::array<float, 6>& c,
                                    double frequencyHz,
                                    double sampleRate) noexcept
    {
        const auto fs = sampleRate > 0.0 ? sampleRate : 48000.0;
        const auto w = 2.0 * juce::MathConstants<double>::pi * frequencyHz / fs;

        // z^-1 y z^-2 evaluados sobre la circunferencia unitaria.
        const auto z1Re = std::cos (w);
        const auto z1Im = -std::sin (w);
        const auto z2Re = z1Re * z1Re - z1Im * z1Im;
        const auto z2Im = 2.0 * z1Re * z1Im;

        const auto numRe = static_cast<double> (c[0]) + c[1] * z1Re + c[2] * z2Re;
        const auto numIm = static_cast<double> (c[1]) * z1Im + c[2] * z2Im;
        const auto denRe = static_cast<double> (c[3]) + c[4] * z1Re + c[5] * z2Re;
        const auto denIm = static_cast<double> (c[4]) * z1Im + c[5] * z2Im;

        const auto numMag = std::sqrt (numRe * numRe + numIm * numIm);
        const auto denMag = std::sqrt (denRe * denRe + denIm * denIm);

        if (denMag < 1.0e-12 || numMag < 1.0e-12)
            return 0.0f;

        return static_cast<float> (20.0 * std::log10 (numMag / denMag));
    }

    /**
        Biquad de segundo orden en forma directa II (DF2T).

        Los coeficientes se calculan con juce::dsp::IIR::ArrayCoefficients
        (la misma matemática que juce::dsp::IIR::Coefficients) para poder
        actualizarlos sin asignar memoria en el audio thread.
    */
    class BiquadFilter
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
            bypassed = false;
            reset();
        }

        void reset() noexcept
        {
            state1 = 0.0;
            state2 = 0.0;
        }

        void setPeaking (float frequencyHz, float q, float gainDb) noexcept
        {
            const auto gain = dbToGain (gainDb);
            assign (juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter (currentSampleRate,
                                                                              clampFrequency (frequencyHz),
                                                                              juce::jmax (0.05f, q),
                                                                              gain));
        }

        void setLowShelf (float frequencyHz, float q, float gainDb) noexcept
        {
            assign (juce::dsp::IIR::ArrayCoefficients<float>::makeLowShelf (currentSampleRate,
                                                                            clampFrequency (frequencyHz),
                                                                            juce::jmax (0.05f, q),
                                                                            dbToGain (gainDb)));
        }

        void setHighShelf (float frequencyHz, float q, float gainDb) noexcept
        {
            assign (juce::dsp::IIR::ArrayCoefficients<float>::makeHighShelf (currentSampleRate,
                                                                             clampFrequency (frequencyHz),
                                                                             juce::jmax (0.05f, q),
                                                                             dbToGain (gainDb)));
        }

        void setLowPass (float frequencyHz, float q) noexcept
        {
            assign (juce::dsp::IIR::ArrayCoefficients<float>::makeLowPass (currentSampleRate,
                                                                           clampFrequency (frequencyHz),
                                                                           juce::jmax (0.05f, q)));
        }

        void setHighPass (float frequencyHz, float q) noexcept
        {
            assign (juce::dsp::IIR::ArrayCoefficients<float>::makeHighPass (currentSampleRate,
                                                                            clampFrequency (frequencyHz),
                                                                            juce::jmax (0.05f, q)));
        }

        void setAllPass (float frequencyHz, float q) noexcept
        {
            const auto fs = currentSampleRate;
            const auto w0 = 2.0 * juce::MathConstants<double>::pi * frequencyHz / fs;
            const auto alpha = std::sin (w0) / (2.0 * q);
            const auto cw = std::cos (w0);
            // Nombres locales con prefijo: b0/b1/b2/a1/a2 son miembros de la clase (C4458).
            const auto c0 = 1.0f - static_cast<float> (alpha);
            const auto c1 = -2.0f * static_cast<float> (cw);
            const auto c2 = 1.0f + static_cast<float> (alpha);
            const auto ca0 = 1.0f + static_cast<float> (alpha);
            const auto ca1 = -2.0f * static_cast<float> (cw);
            const auto ca2 = 1.0f - static_cast<float> (alpha);
            assign (std::array<float, 6> { c0, c1, c2, ca0, ca1, ca2 });
        }

        void setBypassed (bool shouldBeBypassed) noexcept
        {
            bypassed = shouldBeBypassed;
        }

        /** Aplica coeficientes ya calculados (b0,b1,b2,a0,a1,a2). */
        void setCoefficients (const std::array<float, 6>& coefficients) noexcept
        {
            assign (coefficients);
        }

        float processSample (float input) noexcept
        {
            if (bypassed)
                return input;

            // Estados y operaciones en double (entrada/salida siguen en float).
            //
            // Motivo: en DF2T con el HP de 12 Hz del perfil, b1*x vale ~-0.2497
            // y -a1*y vale ~+0.2497; su suma, que es el estado util, queda en
            // ~1.5e-7, cuatro ordenes por debajo. En float32 (7 digitos) esa
            // resta la domina el error de redondeo, y el lazo lo amplifica por
            // 1/(1-r) ~ 900 con el polo en r = 0.99889. Resultado medido
            // (analysis/biquad_floor_isolation.py): un piso 1/f de -89 dBFS en
            // 20-30 Hz que decae hasta -126 dBFS en 300-500 Hz, con un tono de
            // 1 kHz a -18 dBFS a la entrada y sin nada en silencio.
            // Con double el mismo filtro baja a -150 dBFS en esa banda.
            const auto x = static_cast<double> (input);
            const auto y = b0 * x + state1;
            state1 = b1 * x - a1 * y + state2;
            state2 = b2 * x - a2 * y;
            return static_cast<float> (y);
        }

    private:
        static float dbToGain (float decibels) noexcept
        {
            return std::pow (10.0f, decibels / 20.0f);
        }

        float clampFrequency (float frequencyHz) const noexcept
        {
            return juce::jlimit (20.0f, static_cast<float> (currentSampleRate * 0.49), frequencyHz);
        }

        void assign (const std::array<float, 6>& coefficients) noexcept
        {
            const auto a0 = std::abs (coefficients[3]) > 1.0e-12f ? coefficients[3] : 1.0f;

            // Los coeficientes se mantienen en float (es la calibracion ya
            // validada: makeBandCoefficients y biquadMagnitudeDb trabajan con
            // ellos) y se promocionan a double para el calculo por muestra.
            b0 = static_cast<double> (coefficients[0] / a0);
            b1 = static_cast<double> (coefficients[1] / a0);
            b2 = static_cast<double> (coefficients[2] / a0);
            a1 = static_cast<double> (coefficients[4] / a0);
            a2 = static_cast<double> (coefficients[5] / a0);
        }

        double currentSampleRate { 48000.0 };
        double b0 { 1.0 }, b1 { 0.0 }, b2 { 0.0 }, a1 { 0.0 }, a2 { 0.0 };
        double state1 { 0.0 }, state2 { 0.0 };
        bool bypassed { false };
    };

    /** Cadena de hasta 6 biquads + ganancia global suavizada. */
    class BiquadChain
    {
    public:
        static constexpr int maxBands = 6;

        void prepare (double sampleRate)
        {
            currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;

            for (auto& filter : filters)
                filter.prepare (currentSampleRate);

            outputGain.reset (currentSampleRate, 0.02);
            outputGain.setCurrentAndTargetValue (1.0f);
        }

        void reset() noexcept
        {
            for (auto& filter : filters)
                filter.reset();
        }

        void setTuning (const std::array<BiquadBandConfig, maxBands>& bands,
                        int count,
                        float overallGainDb,
                        float eqGainDb,
                        float hfBoostDb,
                        float mfBoostDb)
        {
            activeBands = juce::jlimit (0, maxBands, count);

            for (int i = 0; i < activeBands; ++i)
            {
                const auto& band = bands[static_cast<size_t> (i)];
                auto bandGainDb = band.gainDb;

                if (band.frequencyHz >= 4000.0f)
                    bandGainDb += hfBoostDb;
                else if (band.frequencyHz >= 200.0f)
                    bandGainDb += mfBoostDb;

                bandGainDb = juce::jlimit (-24.0f, 24.0f, bandGainDb);

                filters[static_cast<size_t> (i)].setCoefficients (
                    makeBandCoefficients (band, bandGainDb, currentSampleRate));
            }

            // Los bands no usados quedan planos (peaking 1 kHz, 0 dB).
            const BiquadBandConfig flatBand {};

            for (int i = activeBands; i < maxBands; ++i)
                filters[static_cast<size_t> (i)].setCoefficients (
                    makeBandCoefficients (flatBand, 0.0f, currentSampleRate));

            outputGain.setTargetValue (std::pow (10.0f, (overallGainDb + eqGainDb) / 20.0f));
        }

        float processSample (float input) noexcept
        {
            auto output = input;

            for (int i = 0; i < activeBands; ++i)
                output = filters[static_cast<size_t> (i)].processSample (output);

            return output * outputGain.getNextValue();
        }

    private:
        std::array<BiquadFilter, maxBands> filters;
        juce::SmoothedValue<float> outputGain { 1.0f };
        double currentSampleRate { 48000.0 };
        int activeBands { 0 };
    };
}