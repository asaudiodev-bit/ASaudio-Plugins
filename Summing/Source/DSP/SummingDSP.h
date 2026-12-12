#pragma once

#include "BiquadFilter.h"
#include "../Communication/ParameterLink.h"
#include "ChannelMatch.h"
#include "CrosstalkFilter.h"
#include "ParameterSmoothing.h"
#include "StereoProcessor.h"
#include "Waveshaper.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <cmath>

namespace summing
{
    /**
        Cadena DSP completa de un modo/bus:

            Input trim -> HP local (solo Bus C) -> EQ (6 biquads)     [tasa base]
            -> [ UNA region sobremuestreada:
                   Waveshaper -> Crosstalk -> Stereo M/S -> Glue/Summing ]
            -> DC blocker -> OUTPUT gain                              [tasa base]

        La region sobremuestreada es UNICA: la senal sube una vez, atraviesa
        todas las etapas no lineales y vuelve a bajar. Antes habia dos regiones
        (una en el waveshaper y otra en el glue), con dos pares de FIR y el doble
        de latencia.

        El factor (Off / 2x / 4x / 8x) lo fija PluginProcessor y se puede cambiar en
        caliente: setOversamplingMultiplier() reconstruye el oversampler y
        recalcula la latencia y el delay del camino seco. NO se llama nunca desde
        el hilo de audio.

        Toda la memoria se reserva en prepareToPlay / setOversamplingMultiplier.
        process() no asigna, no toma locks y no hace E/S.
    */
    class SummingDSP
    {
    public:
        void prepare(double sampleRate, int maximumBlockSize, int oversamplingMultiplier = 2);
        void reset();

        /** Se llama desde prepareToPlay con los datos ya cargados del JSON. */
        void loadProfile(const ModeConfig& config, BusId bus);

        /** Factor de sobremuestreo de la region no lineal: 1 (Off), 2, 4 u 8.

            RECONSTRUYE el oversampler (initProcessing reserva memoria) y
            recalcula la latencia del camino seco del bypass. Llamar SOLO desde el
            hilo de mensajes, con el procesado de audio suspendido o protegido por
            el SpinLock del processor. No es seguro llamarlo desde process().

            Conserva el perfil cargado, los parametros y el estado del bypass. */
        void setOversamplingMultiplier(int multiplier);

        /** Factor actual: 1 = Off, 2 = 2x, 4 = 4x, 8 = 8x. */
        int getOversamplingMultiplier() const noexcept { return osMultiplier; }

        /** INPUT y OUTPUT son los unicos niveles variables. El DRIVE y el WIDTH
            ya no se controlan desde la UI: quedan fijos en las constantes de
            abajo (fixedDriveDb y fixedStereoWidth). */
        void setParameters(float newInputTrimDb,
            float outputGainDb) noexcept;

        //==========================================================================
        // VALORES FIJOS (antes eran los knobs DRIVE y WIDTH).
        //
        // Para tocarlos a mano, cambiar el valor aca y recompilar.

        /** Ancho estereo de TODAS las cadenas (A-D y Mix).
            1.0 = 100 % (neutro, igual al original medido), 1.1 = 110 %, 0.9 = 90 %.
            Rango util 0.0 (mono) .. 2.0 (200 %); StereoProcessor lo limita a ese rango.
            Solo escala el SIDE: el MID no cambia, asi que con valores > 1.0 el nivel
            de los programas muy anchos sube un poco. */
        static constexpr float fixedStereoWidth{ 1.0f };

        /** Drive del waveshaper en dB (0 = punto de calibracion medido). */
        static constexpr float fixedDriveDb{ 0.0f };

        /** Bypass interno (PWR) con latencia CONSTANTE.

            La latencia reportada al host no cambia al conmutar: la senal seca
            atraviesa un delay de exactamente getProcessingLatency() muestras y
            se mezcla con la procesada mediante un fundido de 20 ms, de modo que
            el host sigue compensando lo mismo y la fase del sumado no se rompe.
            Seguro para el hilo de audio: no asigna ni toma locks.
        */
        void setBypassed(bool shouldBypass) noexcept;

        bool isBypassed() const noexcept { return bypassed; }

        /** Interruptor de USUARIO del piso de ruido (checkbox "Noise floor" de
            Settings, por defecto ENCENDIDO).

            El piso es ruido blanco gaussiano (ver noiseFloorRmsDb) y se suma al
            final de la cadena, justo despues del OUTPUT, de modo que no depende
            de la ganancia del knob. Solo escribe un atomic: seguro desde el hilo
            de mensajes sin suspender el procesado.

            Este interruptor es independiente del ROL del bus: en Mix Bus el
            original no tiene ruido, asi que esa cadena no suma ruido aunque el
            interruptor este encendido (ver isNoiseFloorActive()).

            OJO al medir: cada instancia con ruido (A, B, C y D) aporta el suyo,
            descorrelacionado entre si y entre canales. La suma de n fuentes
            incoherentes sube el piso 10*log10(n). */
        void setNoiseFloorEnabled(bool shouldEnable) noexcept
        {
            noiseFloorEnabled.store(shouldEnable, std::memory_order_relaxed);
        }

        /** Estado del interruptor de usuario (no incluye el rol del bus). */
        bool isNoiseFloorEnabled() const noexcept
        {
            return noiseFloorEnabled.load(std::memory_order_relaxed);
        }

        /** true si esta cadena SUMA ruido ahora mismo: interruptor de usuario
            encendido Y el bus tiene ruido (A-D si, Mix no). */
        bool isNoiseFloorActive() const noexcept
        {
            return noiseFloorEnabled.load(std::memory_order_relaxed)
                && noiseFloorHasRole.load(std::memory_order_relaxed);
        }

        void process(juce::AudioBuffer<float>& buffer, int startSample, int numSamples) noexcept;

        bool isProfileLoaded() const noexcept { return profileLoaded; }

        /** Latencia introducida por la region sobremuestreada (muestras, tasa base).
            Con el oversampling en Off devuelve 0. */
        float getProcessingLatency() const noexcept;

    private:
        void applyToneIfNeeded(float eqGainDb, float hfBoostDb, float mfBoostDb) noexcept;
        void applyVariation(BusId bus) noexcept;

        /** Respuesta (dB, suma de los 6 bands) de la curva medida en una frecuencia. */
        float eqBandsResponseDb(float frequencyHz) const noexcept;

        /** Ganancia de salida suavizada (parametro OUTPUT). */
        void applyOutputGain(float* left, float* right, int numSamples) noexcept;

        /** Suma el piso de ruido blanco (si esta activado) sobre el bloque. */
        void addNoiseFloorToBlock(float* left, float* right, int numSamples) noexcept;

        // Region sobremuestreada unica: sube, aplica las etapas no lineales y baja.
        // Con el factor en Off (1) las etapas se aplican directamente a la tasa base.
        void processNonlinearRegion(float* left, float* right, int numSamples,
            float driveLinear, float glue, float summingGain) noexcept;
        void applyNonlinearSamples(float* left, float* right, int numSamples,
            float driveLinear, float glue, float summingGain) noexcept;
        void processGlueSamples(float* left, float* right, int numSamples,
            float glue, float summingGain) noexcept;

        //==========================================================================
        // Bypass con latencia constante.
        void prepareBypassPath(int maxBlockSize);
        void resetBypassPath() noexcept;
        void resetWetState() noexcept;
        void processChunk(float* left, float* right, int numSamples) noexcept;
        void processWetBlock(float* left, float* right, int numSamples) noexcept;
        void mixWithDelayedDry(float* wetLeft, float* wetRight,
            const float* dryLeft, const float* dryRight,
            int numSamples) noexcept;
        void outputDelayedDryOnly(float* left, float* right, int numSamples) noexcept;

        std::array<BiquadBandConfig, 6> baseBands{};
        int numBands{ 0 };
        float overallGainDb{ 0.0f };
        BusId currentBus{ BusId::busA };

        BiquadChain eqLeft;
        BiquadChain eqRight;

        BiquadFilter highPassLeft;
        BiquadFilter highPassRight;
        SmoothedParameter<float> highPassTrim;
        float lastHighPassFrequency{ -1.0f };
        bool highPassEnabled{ false };
        static constexpr float busCHighPassHz = 80.0f;

        Waveshaper shaper;
        SmoothedParameter<float> driveGain;
        // INPUT y OUTPUT usan rampa multiplicativa (exponencial) con el MISMO
        // tiempo: asi, con GAIN COMP, input_gain * output_gain se mantiene
        // exactamente constante durante toda la transicion (sin pico ni hueco).
        // Arrancan en 1.0 (0 dB): la rampa multiplicativa no admite 0.
        SmoothedParameter<float, juce::ValueSmoothingTypes::Multiplicative> inputGain{ 1.0f };
        SmoothedParameter<float, juce::ValueSmoothingTypes::Multiplicative> outputGain{ 1.0f };

        CrosstalkFilter crosstalk;

        StereoProcessor stereo;
        bool summingEnabled{ false };
        float summingGainDb{ 0.0f };
        juce::SmoothedValue<float> glueAmount{ 0.0f };

        // Region sobremuestreada unica (shaper + crosstalk + stereo + glue).
        // Se construye en prepare() y en setOversamplingMultiplier(); con el
        // factor en Off el puntero es nulo y las etapas corren a tasa base.
        std::unique_ptr<juce::dsp::Oversampling<float>> chainOversampling;
        int osMultiplier{ 1 };

        float lastEqGainDb{ 1.0e9f };
        float lastHfBoostDb{ 1.0e9f };
        float lastMfBoostDb{ 1.0e9f };

        //==========================================================================
        // Bypass con latencia constante (PWR).
        //
        // POR QUE NO SE PUEDE DEVOLVER LA ENTRADA SIN RETARDO: el host compensa
        // la latencia REPORTADA de forma fija. Si al conmutar devolvieramos la
        // senal seca sin retardo, la pista se adelantaria respecto del resto de
        // las pistas y se romperia la fase del sumado. Por eso la senal seca
        // pasa por un delay de exactamente la latencia de la cadena.
        std::vector<float> dryScratchLeft;   // reservado en prepare()
        std::vector<float> dryScratchRight;

        juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelayLeft;
        juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelayRight;
        int dryDelaySamples{ 0 };

        /** Fundido del bypass: 0 = solo procesado (wet), 1 = solo seco (dry). */
        juce::SmoothedValue<float> dryMix{ 0.0f };
        bool bypassed{ false };

        /** true mientras el estado humedo ya se limpio en el bypass total. Evita
            repetir resetWetState() en cada bloque mientras dura el bypass. */
        bool wetStateResetWhileDry{ false };

        // DC blocker (1 polo) a 5 Hz: quita el DC del waveshaper sin tocar los
        // graves audibles (-0.26 dB a 20 Hz, 0.00 dB de 50 Hz en adelante).
        // Va ANTES del gain de OUTPUT para que el knob controle la senal limpia.
        //
        // OJO: el coeficiente del lazo es el POLO R = exp(-2*pi*fc/fs) ~ 0.99935,
        // no (1 - exp(...)). Con el valor pequeno el filtro se comportaba como
        // diferenciador y atenuaba 17.7 dB a 1 kHz (ver
        // analysis/dcblocker_frequency_check.py).
        struct DcBlocker {
            void prepare(double sr) noexcept
            {
                pole = static_cast<float> (std::exp(-2.0 * juce::MathConstants<double>::pi
                    * cutoffHz / sr));
            }
            void reset() noexcept { x1[0] = x1[1] = y1[0] = y1[1] = 0.0f; }
            inline void process(float& l, float& r) noexcept
            {
                const auto yl = l - x1[0] + pole * y1[0];
                const auto yr = r - x1[1] + pole * y1[1];
                x1[0] = l; y1[0] = yl;
                x1[1] = r; y1[1] = yr;
                l = yl; r = yr;
            }
            static constexpr double cutoffHz = 5.0;
            float pole = 0.0f;
            std::array<float, 2> x1{ 0.0f, 0.0f }, y1{ 0.0f, 0.0f };
        } dcBlocker;

        ChannelMatch channelMatch;

        double currentSampleRate{ 48000.0 };
        int maximumBlockSize{ 0 };
        bool profileLoaded{ false };

        //==========================================================================
        // Piso de ruido del original (-118 dBFS gaussiano, BUS A-D; nada en MIX).
        //
        // Ruido gaussiano generado sumando 3 uniformes (aprox. Box-Muller ligero),
        // escalado a -118 dBFS RMS. Se aplica al final, despues del OUTPUT,
        // para que sea un piso fijo y no dependa de la ganancia del knob.
        //
        // En Mix Bus el original no tiene ruido medido: loadProfile() pone
        // noiseFloorHasRole = false en esa cadena. El interruptor de usuario
        // (noiseFloorEnabled) es aparte, para que apagar y encender el piso desde
        // Settings no cambie el rol de ningun bus.
        //
        // Dos generadores independientes (L y R) para que el ruido no sea mono,
        // y semilla distinta por bus en loadProfile() para que las instancias
        // no reproduzcan la misma secuencia.
        static constexpr float noiseFloorRmsDb = -118.0f;
        std::atomic<bool> noiseFloorEnabled{ true };    // interruptor de usuario
        std::atomic<bool> noiseFloorHasRole{ true };    // false solo en Mix Bus
        float noiseAmplitude{ 0.0f };       // rms * sqrt(3) * sqrt(3) (3 uniformes)
        std::uint32_t rngLeft{ 0x9e3779b9u };
        std::uint32_t rngRight{ 0x7f4a7c15u };
    };
}