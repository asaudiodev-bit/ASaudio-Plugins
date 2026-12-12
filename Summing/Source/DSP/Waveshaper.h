#pragma once

#include "../Utils/JSONLoader.h"

#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>

namespace summing
{
    class Waveshaper
    {
    public:
        /** Prepara la etapa para la tasa a la que va a CORRER, no para la tasa base.

            Esta etapa ya no tiene oversampling propio: la region sobremuestreada
            es unica por cadena y vive en SummingDSP. Por eso aqui se recibe la
            tasa efectiva (fs base * factor de oversampling), que es la que
            determina el seguidor de media del termino par.

            No reserva memoria. */
        void prepare(double processingSampleRate) noexcept
        {
            const auto rate = processingSampleRate > 0.0 ? processingSampleRate : 48000.0;

            // Seguidor de la media del rectificado (ver rectificationCoefficient).
            // Corre a la tasa de proceso: si la region va a 2x, 2x.
            rectDcAlpha = static_cast<float> (1.0 - std::exp(-juce::MathConstants<double>::twoPi
                                                             * rectDcHz / rate));

            reset();
        }

        void reset() noexcept
        {
            rectDcState[0] = 0.0f;
            rectDcState[1] = 0.0f;
        }

        void setConfig(const WaveshaperConfig& config)
        {
            coefficients = config.coefficients;
            numCoefficients = juce::jlimit(0, WaveshaperConfig::maxCoefficients, config.numCoefficients);
            degree = config.degree;
            inputScale = juce::jmax(0.0001f, config.inputScale);
            loadedLutSize = config.loadedLutSize;
            referenceLut = config.lut;

            // Pendiente local en el borde del rango medido. La curva del JSON solo
            // cubre +/-1.0 (amplitud de calibracion). Fuera de ese rango se extrapola
            // linealmente con esta pendiente en lugar de dejar que la LUT clampee,
            // que era la causa del "flat top" desde -8 dBFS.
            constexpr float edgeProbe = 0.02f;
            edgeValuePos = evaluateChebyshev(1.0f);
            edgeValueNeg = evaluateChebyshev(-1.0f);
            edgeSlope = (edgeValuePos - evaluateChebyshev(1.0f - edgeProbe)) / edgeProbe;

            // Tabla en [-lutDomain, lutDomain]. Hasta |u| = kneeStart la curva es
            // identica a la medida (polinomio + extrapolacion lineal); mas alla
            // entra el codo de saturacion suave (ver extraBeyondEdge).
            lookup.initialise([this](float normalisedInput)
                {
                    const auto magnitude = std::abs(normalisedInput);

                    if (magnitude <= 1.0f)
                        return evaluateChebyshev(normalisedInput);

                    return normalisedInput > 0.0f ? edgeValuePos + extraBeyondEdge(magnitude)
                                                  : edgeValueNeg - extraBeyondEdge(magnitude);
                }, -lutDomain, lutDomain,
                static_cast<size_t> (WaveshaperConfig::lutSize * 3));

            initialised = true;
        }

        /** Aplica la curva a un bloque estereo, in-place, a la tasa de proceso.

            Sin oversampling propio: la senal llega ya sobremuestreada desde
            SummingDSP y se devuelve sin bajar. Si no hay curva cargada deja la
            senal intacta (la region sobremuestreada sigue corriendo, para que la
            latencia no cambie).

            No asigna memoria ni toma locks. */
        void processBlock(float* left, float* right, int numSamples, float driveLinear) noexcept
        {
            if (numSamples <= 0 || !initialised)
                return;

            // Pre-ganancia: lleva la senal hacia la zona no lineal de la curva.
            // Post-ganancia: compensa exactamente esa ganancia para mantener
            // nivel unitario en todo el recorrido del control DRIVE.
            const auto safeDrive = juce::jmax(1.0e-4f, driveLinear);
            const auto preGain = safeDrive / inputScale;
            const auto postGain = 1.0f / safeDrive;

            for (int i = 0; i < numSamples; ++i)
            {
                const auto uL = left[i] * preGain;
                const auto uR = right[i] * preGain;

                left[i] = shapeSample(uL, postGain, rectDcState[0]);
                right[i] = shapeSample(uR, postGain, rectDcState[1]);
            }
        }

        // Mantenemos processSample para compatibilidad (sin oversampling, fallback).
        float processSample(float input, float driveLinear) noexcept
        {
            if (!initialised)
                return input;

            // Misma compensacion de ganancia que processBlock: nivel unitario.
            const auto safeDrive = juce::jmax(1.0e-4f, driveLinear);
            return shapeSample(input * (safeDrive / inputScale), 1.0f / safeDrive,
                               rectDcState[0]);
        }

        bool isInitialised() const noexcept { return initialised; }

    private:
        /** Etapa no lineal de una muestra ya normalizada (u = x * preGain).

            Curva calibrada por Chebyshev (parte impar: reproduce los armonicos
            impares de la referencia) mas un termino par lineal en amplitud, que es
            el que aporta la serie armonica par medida en E1.

            El termino par NO se divide por drive, asi el "pegamento" crece con el
            control DRIVE; a drive = 0 dB coincide exactamente con el valor medido.
            Se le resta la media lenta del rectificado para que no emita DC: en la
            referencia los armonicos pares son planos en dBc de -30 a -6 dBFS y su
            DC esta 47 dB por debajo de lo que daria un rectificador simple, o sea
            que ese mecanismo trabaja acoplado en alterna. */
        float shapeSample(float u, float postGain, float& dcState) noexcept
        {
            const auto magnitude = std::abs(u);

            dcState += rectDcAlpha * (magnitude - dcState);

            return evaluateCurve(u) * postGain
                 + rectificationCoefficient * (magnitude - dcState);
        }

        /** Curva calibrada evaluada en u.

            Dentro de [-lutDomain, lutDomain] se usa la tabla interpolada. Fuera
            se sigue la misma funcion analitica (extraBeyondEdge), asi que la
            curva es continua y simetrica en los dos signos. */
        float evaluateCurve(float u) const noexcept
        {
            if (u > lutDomain)
                return edgeValuePos + extraBeyondEdge(u);

            if (u < -lutDomain)
                return edgeValueNeg - extraBeyondEdge(-u);

            return lookup.processSampleUnchecked(u);
        }

        /** Salida que se suma al valor del borde (|u| = 1) para |u| > 1.

            - Entre 1 y kneeStart: extrapolacion lineal con la pendiente del borde
              (igual que antes: no cambia nada de lo calibrado).
            - Mas alla de kneeStart: codo tipo tanh. Empalma con la misma pendiente
              y curvatura (continuo, sin esquinas = sin aliasing extra) y tiende a
              un techo, asi que subir INPUT o DRIVE satura cada vez mas. */
        float extraBeyondEdge(float magnitude) const noexcept
        {
            const auto excess = magnitude - kneeStart;

            if (excess <= 0.0f)
                return edgeSlope * (magnitude - 1.0f);

            return edgeSlope * ((kneeStart - 1.0f) + kneeWidth * std::tanh(excess / kneeWidth));
        }

        float evaluateChebyshev(float x) const noexcept
        {
            if (numCoefficients <= 0)
                return x;

            float previous = 1.0f;
            float current = x;
            float result = coefficients[0];

            if (numCoefficients > 1)
                result += coefficients[1] * current;

            for (int order = 2; order < numCoefficients; ++order)
            {
                const auto next = 2.0f * x * current - previous;
                result += coefficients[static_cast<size_t>(order)] * next;
                previous = current;
                current = next;
            }

            return result;
        }

        std::array<float, WaveshaperConfig::maxCoefficients> coefficients{};
        std::array<float, WaveshaperConfig::lutSize> referenceLut{};
        juce::dsp::LookupTableTransform<float> lookup;

        float inputScale{ 0.4f };

        /** Dominio de la LUT en unidades normalizadas (1.0 = limite del rango medido). */
        static constexpr float lutDomain = 3.0f;

        /** Pendiente del polinomio en el borde del rango medido (extrapolacion). */
        float edgeSlope{ 0.0f };

        /** Valor de la curva en u = +1 y u = -1 (borde del rango medido). */
        float edgeValuePos{ 0.0f }, edgeValueNeg{ 0.0f };

        /** Donde empieza a saturar (en unidades u). 1.26 = pico de -6 dBFS con
            INPUT y DRIVE en 0 dB; por debajo todo es identico a la medicion.
            Con +X dB de INPUT/DRIVE el codo se alcanza X dB antes. */
        static constexpr float kneeStart = 1.26f;

        /** Anchura del codo (en u): menor = satura mas duro, mayor = mas suave.
            El techo de la curva es edgeSlope * kneeWidth por encima del codo. */
        static constexpr float kneeWidth = 1.5f;

        /** Coeficiente del termino par medido en la referencia.

            El barrido de nivel (-30 a -6 dBFS, `analysis/sweep_e1_levels.py`) da una
            serie armonica par PLANA en dBc: H2 -60.0, H4 -74.1, H6 -81.2, H8 -86.0,
            H10 -89.6. Es decir, un mecanismo lineal en amplitud y no una curva
            asimetrica. Con este unico valor el modelo reproduce esos cinco
            armonicos con error <= 0.3 dB de -30 a -12 dBFS. */
        static constexpr float rectificationCoefficient = 9.17e-4f;

        /** Corte del seguidor de media que elimina el DC del termino par (Hz). */
        static constexpr double rectDcHz = 10.0;

        float rectDcAlpha{ 6.5e-4f };
        std::array<float, 2> rectDcState{ 0.0f, 0.0f };

        int numCoefficients{ 0 };
        int degree{ 7 };
        int loadedLutSize{ 0 };
        bool initialised{ false };
    };
}