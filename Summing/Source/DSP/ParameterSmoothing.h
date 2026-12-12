#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

namespace summing
{
    /**
        Envoltorio de juce::SmoothedValue para parámetros de audio.
        Se prepara en prepareToPlay; next() es seguro en el audio thread.
        SmoothingType = Multiplicative da rampas exponenciales (lineales en dB):
        el valor inicial y los objetivos deben ser > 0 (ganancias lineales).
    */
    template <typename SampleType = float,
        typename SmoothingType = juce::ValueSmoothingTypes::Linear>
    class SmoothedParameter
    {
    public:
        explicit SmoothedParameter(SampleType initialValue = {})
            : smoothedValue(initialValue)
        {
        }

        void prepare(double sampleRate, double rampSeconds = 0.02)
        {
            smoothedValue.reset(sampleRate, rampSeconds);
            smoothedValue.setCurrentAndTargetValue(smoothedValue.getTargetValue());
        }

        void setTarget(SampleType target) noexcept
        {
            smoothedValue.setTargetValue(target);
        }

        SampleType next() noexcept
        {
            return smoothedValue.getNextValue();
        }

        SampleType current() const noexcept
        {
            return smoothedValue.getCurrentValue();
        }

        /** Avanza la rampa numSamples sin devolver valores.
            Necesario cuando el parametro se aplica una vez por bloque
            (p. ej. el drive del waveshaper con oversampling). */
        void skip(int numSamples) noexcept
        {
            smoothedValue.skip(numSamples);
        }

        void snap(SampleType value) noexcept
        {
            smoothedValue.setCurrentAndTargetValue(value);
        }

        bool isSmoothing() const noexcept
        {
            return smoothedValue.isSmoothing();
        }

    private:
        juce::SmoothedValue<SampleType, SmoothingType> smoothedValue;
    };
}