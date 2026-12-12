#include "SummingDSP.h"

#include "Utils/Hash.h"

#include <algorithm>
#include <cmath>

namespace summing
{
    namespace
    {
        float decibelsToGain(float decibels) noexcept
        {
            return std::pow(10.0f, decibels / 20.0f);
        }
    }

    void SummingDSP::prepare(double sampleRate, int maximumBlock, int oversamplingMultiplier)
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        maximumBlockSize = juce::jmax(1, maximumBlock);

        eqLeft.prepare(currentSampleRate);
        eqRight.prepare(currentSampleRate);
        highPassLeft.prepare(currentSampleRate);
        highPassRight.prepare(currentSampleRate);
        highPassTrim.prepare(currentSampleRate, 0.02);
        driveGain.prepare(currentSampleRate, 0.02);
        inputGain.prepare(currentSampleRate, 0.02);
        outputGain.prepare(currentSampleRate, 0.02);

        crosstalk.prepare(currentSampleRate);

        glueAmount.reset(currentSampleRate, 0.05);
        glueAmount.setCurrentAndTargetValue(0.0f);

        // DC blocker (5 Hz, 1 polo, antes del output gain).
        dcBlocker.prepare(currentSampleRate);

        // Correccion de canales (magnitud + fase L/R del original).
        channelMatch.prepare(currentSampleRate);

        // Amplitud del piso de ruido gaussiano (-118 dBFS). Suma de 3 uniformes
        // en [-1, 1] ~ gaussiano con varianza 3 * (1/3) = 1, asi que el RMS
        // final es 10^(dB/20). Amplitud maxima de la suma = 3.
        noiseAmplitude = static_cast<float> (std::pow(10.0, noiseFloorRmsDb / 20.0)
            * std::sqrt(3.0));  // 3 uniformes

        // Region sobremuestreada unica. Prepara tambien el waveshaper y el
        // estereo a la tasa de proceso y el camino seco del bypass (su retardo
        // depende de la latencia, que depende del factor).
        osMultiplier = 0;
        chainOversampling.reset();
        setOversamplingMultiplier(oversamplingMultiplier);

        lastEqGainDb = 1.0e9f;
        lastHfBoostDb = 1.0e9f;
        lastMfBoostDb = 1.0e9f;
        lastHighPassFrequency = -1.0f;

        reset();
    }

    void SummingDSP::reset()
    {
        eqLeft.reset();
        eqRight.reset();
        highPassLeft.reset();
        highPassRight.reset();
        crosstalk.reset();
        stereo.reset();

        driveGain.snap(1.0f);
        inputGain.snap(1.0f);
        highPassTrim.snap(1.0f);
        outputGain.snap(1.0f);
        glueAmount.setCurrentAndTargetValue(glueAmount.getTargetValue());

        shaper.reset();

        if (chainOversampling != nullptr)
            chainOversampling->reset();

        dcBlocker.reset();

        channelMatch.reset();

        // El camino de bypass tambien se limpia: no queda audio viejo en el
        // delay de la senal seca y el fundido queda en su valor objetivo.
        resetBypassPath();

        // Tras un reset completo la cadena humeda ya esta limpia: si seguimos en
        // bypass total no hace falta volver a limpiarla en el proximo bloque.
        wetStateResetWhileDry = false;
    }

    void SummingDSP::setOversamplingMultiplier(int multiplier)
    {
        const auto clamped = multiplier >= 8 ? 8 : (multiplier >= 4 ? 4 : (multiplier >= 2 ? 2 : 1));

        const auto alreadyRight = clamped == osMultiplier
            && ((clamped == 1) == (chainOversampling == nullptr));

        if (alreadyRight)
            return;

        osMultiplier = clamped;

        if (clamped == 1)
        {
            // Off: sin subida/bajada. Las etapas no lineales corren a la tasa base.
            chainOversampling.reset();
        }
        else
        {
            // Se reconstruye siempre: el factor no se puede cambiar en un
            // oversampler ya construido y initProcessing() hay que repetirlo igual.
            // 2 canales, FIR half-band equiripple, maxima calidad y latencia
            // entera (asi setLatencySamples() puede reportar un valor exacto).
            // El factor se pasa como exponente en base 2: 1 -> 2x, 2 -> 4x, 3 -> 8x.
            chainOversampling = std::make_unique<juce::dsp::Oversampling<float>>(
                static_cast<size_t> (2),
                static_cast<size_t> (clamped == 8 ? 3 : (clamped == 4 ? 2 : 1)),
                juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,
                true,
                true);

            // initProcessing() recibe el maximo de muestras por bloque a la TASA
            // BASE (processSamplesUp/Down se llaman por trozos de ese tamano).
            // jmax(1, ...) cubre el caso de un cambio de ajuste antes de que el
            // host haya llamado a prepareToPlay.
            chainOversampling->initProcessing(static_cast<size_t> (juce::jmax(1, maximumBlockSize)));
            chainOversampling->reset();
        }

        // Tasa real a la que corren las etapas de la region no lineal.
        const auto processingRate = currentSampleRate * static_cast<double> (osMultiplier);
        // El waveshaper recalcula su seguidor de media a la tasa de proceso.
        // OJO: no tiene oversampling propio, solo necesita saber a que ritmo corre.
        shaper.prepare(processingRate);

        // El estanqueo del ancho estereo tiene que durar lo mismo en ms.
        // setProcessingSampleRate NO borra la calibracion del perfil.
        stereo.setProcessingSampleRate(processingRate);

        // La latencia cambio -> hay que rehacer el retardo del camino seco.
        prepareBypassPath(juce::jmax(1, maximumBlockSize));
    }

    void SummingDSP::processGlueSamples(float* left, float* right, int numSamples,
        float glue, float summingGain) noexcept
    {
        // Continuidad al acercarse a glue = 0: con density = 1 + 3*glue, un glue
        // apenas por encima del umbral aplicaba tanh(x) (que ya satura) mientras
        // que por debajo se aplicaba lineal -> salto de nivel y de THD en el
        // primer tramo del control. Con density = 4*glue, tanh(x*d)/d -> x
        // cuando glue -> 0, asi que la transicion es continua.
        const auto applySoftClip = glue > 1.0e-4f;
        const auto density = glue * 4.0f;
        const auto invDensity = applySoftClip ? 1.0f / density : 1.0f;

        if (applySoftClip)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                left[i] = std::tanh(left[i] * density) * invDensity * summingGain;
                right[i] = std::tanh(right[i] * density) * invDensity * summingGain;
            }
        }
        else
        {
            // Sin soft-clip sigue habiendo ganancia de suma (Mix Bus) o unidad.
            for (int i = 0; i < numSamples; ++i)
            {
                left[i] *= summingGain;
                right[i] *= summingGain;
            }
        }
    }

    void SummingDSP::applyNonlinearSamples(float* left, float* right, int numSamples,
        float driveLinear, float glue, float summingGain) noexcept
    {
        // Orden de la cadena: waveshaper -> crosstalk -> estereo -> glue.
        // Todo dentro de la misma region sobremuestreada.
        shaper.processBlock(left, right, numSamples, driveLinear);

        for (int i = 0; i < numSamples; ++i)
        {
            auto leftSample = left[i];
            auto rightSample = right[i];

            crosstalk.process(leftSample, rightSample);
            stereo.process(leftSample, rightSample);

            left[i] = leftSample;
            right[i] = rightSample;
        }

        processGlueSamples(left, right, numSamples, glue, summingGain);
    }

    void SummingDSP::processNonlinearRegion(float* left, float* right, int numSamples,
        float driveLinear, float glue, float summingGain) noexcept
    {
        if (numSamples <= 0)
            return;

        // Sin oversampling: las etapas se aplican directamente a la tasa base.
        // La latencia es 0 y el camino seco del bypass no retarda nada.
        if (chainOversampling == nullptr)
        {
            applyNonlinearSamples(left, right, numSamples, driveLinear, glue, summingGain);
            return;
        }

        // Con oversampling: sube -> etapa no lineal -> baja, por trozos del
        // tamano reservado en initProcessing().
        int processed = 0;

        while (processed < numSamples)
        {
            const auto chunk = juce::jmin(numSamples - processed, maximumBlockSize);

            const float* inputChannels[2] = { left + processed, right + processed };
            const juce::dsp::AudioBlock<const float> inputBlock(inputChannels, 2,
                static_cast<size_t>(chunk));

            // Bloque sobremuestreado gestionado internamente por JUCE: es una
            // vista sobre su buffer, no una asignacion.
            auto oversampled = chainOversampling->processSamplesUp(inputBlock);

            applyNonlinearSamples(oversampled.getChannelPointer(0),
                oversampled.getChannelPointer(1),
                static_cast<int> (oversampled.getNumSamples()),
                driveLinear, glue, summingGain);

            float* outputChannels[2] = { left + processed, right + processed };
            juce::dsp::AudioBlock<float> outputBlock(outputChannels, 2,
                static_cast<size_t> (chunk));

            chainOversampling->processSamplesDown(outputBlock);
            processed += chunk;
        }
    }

    float SummingDSP::getProcessingLatency() const noexcept
    {
        return chainOversampling != nullptr ? chainOversampling->getLatencyInSamples() : 0.0f;
    }

    void SummingDSP::prepareBypassPath(int maxBlockSize)
    {
        const auto blockSize = juce::jmax(1, maxBlockSize);

        dryScratchLeft.assign(static_cast<size_t> (blockSize), 0.0f);
        dryScratchRight.assign(static_cast<size_t> (blockSize), 0.0f);

        // Retardo = latencia real de la cadena (la region sobremuestreada). Tiene
        // que coincidir con lo reportado al host: setLatencySamples() usa este
        // mismo valor redondeado. Con el oversampling en Off es 0.
        dryDelaySamples = juce::jmax(0, static_cast<int> (std::lround(getProcessingLatency())));

        if (dryDelaySamples > 0)
        {
            juce::dsp::ProcessSpec spec{ currentSampleRate,
                                          static_cast<juce::uint32> (blockSize),
                                          1 };

            dryDelayLeft.prepare(spec);
            dryDelayRight.prepare(spec);

            // setMaximumDelayInSamples() reserva memoria: solo en prepare().
            dryDelayLeft.setMaximumDelayInSamples(dryDelaySamples);
            dryDelayRight.setMaximumDelayInSamples(dryDelaySamples);

            dryDelayLeft.setDelay(static_cast<float> (dryDelaySamples));
            dryDelayRight.setDelay(static_cast<float> (dryDelaySamples));
        }

        dryMix.reset(currentSampleRate, 0.02); // fundido de 20 ms
        dryMix.setCurrentAndTargetValue(bypassed ? 1.0f : 0.0f);
    }

    void SummingDSP::resetBypassPath() noexcept
    {
        if (dryDelaySamples > 0)
        {
            dryDelayLeft.reset();
            dryDelayRight.reset();
        }

        // Sin fundido pendiente: el estado queda en el valor objetivo.
        dryMix.setCurrentAndTargetValue(bypassed ? 1.0f : 0.0f);
    }

    void SummingDSP::resetWetState() noexcept
    {
        // A6: al quedar en bypass total (fundido terminado) la cadena humeda no
        // se ejecuta. Se limpia UNA sola vez para que, al reactivar PWR, entre
        // con biquads y oversamplers a cero en lugar de arrastrar el estado de
        // antes del bypass (que producia un transitorio al volver).
        // No asigna memoria: Oversampling::reset() solo limpia sus buffers.
        eqLeft.reset();
        eqRight.reset();
        highPassLeft.reset();
        highPassRight.reset();
        crosstalk.reset();
        stereo.reset();
        shaper.reset();

        if (chainOversampling != nullptr)
            chainOversampling->reset();

        dcBlocker.reset();
    }

    void SummingDSP::setBypassed(bool shouldBypass) noexcept
    {
        if (bypassed == shouldBypass)
            return;

        bypassed = shouldBypass;

        // setTargetValue() programa la rampa de 20 ms configurada en prepare().
        dryMix.setTargetValue(bypassed ? 1.0f : 0.0f);
    }

    void SummingDSP::loadProfile(const ModeConfig& config, BusId bus)
    {
        currentBus = bus;
        baseBands = config.eq.bands;
        numBands = config.eq.valid ? juce::jlimit(0, static_cast<int> (baseBands.size()), config.eq.numBands) : 0;
        overallGainDb = config.eq.valid ? config.eq.overallGainDb : 0.0f;

        applyVariation(bus);

        // Semilla del piso de ruido blanco por bus: cada instancia genera una
        // secuencia distinta para que la suma de los cinco buses sea incoherente
        // (si fueran identicas se sumarian en fase y el piso subiria 14 dB en
        // lugar de 7). xorshift32 necesita estado distinto de cero: se fuerza el
        // bit bajo.
        {
            const auto noiseSeed = hash::forString(busIdToString(bus));
            rngLeft = (noiseSeed ^ 0x9e3779b9u) | 1u;
            rngRight = (noiseSeed ^ 0x7f4a7c15u) | 1u;
        }

        // La ganancia global viene del perfil (overall_gain_db). Ya no se ancla a
        // 1 kHz: los perfiles se recalibraron sobre material real y esa ganancia
        // compensa la sonoridad de la curva completa, de modo que insertar el
        // plugin no sube el nivel (delta medida: 0.0 dB sobre los cuatro buses).
        // Se conserva la forma tonal medida: peso en graves sin ganar volumen.
        //
        // Red de seguridad: si por algun motivo se carga un perfil viejo (los
        // datos por impulso traian +6.1 dB @ 1 kHz), se corrige para no romper
        // la ganancia unitaria. Umbral en 3 dB (antes 1.5): las curvas medidas
        // de Bus C y Bus D tienen +1.6 / -1.7 dB reales a 1 kHz y no deben
        // normalizarse; los datos viejos (+6.1 dB) siguen cayendo en la red.
        if (config.eq.valid && numBands > 0)
        {
            const auto responseAt1k = overallGainDb + eqBandsResponseDb(1000.0f);

            if (std::abs(responseAt1k) > 3.0f)
                overallGainDb -= responseAt1k;
        }

        eqLeft.setTuning(baseBands, numBands, overallGainDb, 0.0f, 0.0f, 0.0f);
        eqRight.setTuning(baseBands, numBands, overallGainDb, 0.0f, 0.0f, 0.0f);

        shaper.setConfig(config.shaper);

        crosstalk.setConfig(config.crosstalk);
        crosstalk.setAmount(1.0f);

        stereo.setConfig(config.stereo);
        stereo.setWidth(fixedStereoWidth);

        // Correccion de canales (magnitud + fase L/R del original).
        channelMatch.setConfig(config.channelMatch);

        // Piso de ruido: en Mix Bus el original no tiene ruido medido. Esto fija el
        // ROL del bus; el interruptor de usuario (Settings) no se toca aca.
        noiseFloorHasRole.store(bus != BusId::mixBus, std::memory_order_relaxed);

        summingEnabled = bus == BusId::mixBus && config.summing.available;
        summingGainDb = config.summing.sumGainDb;

        // El HP local de Bus C se mantiene implementado pero desactivado: el
        // perfil medido con material real muestra +2.5 dB @ 50 Hz en Bus C, es
        // decir que el equipo no corta graves. Un HP de 80 Hz contradecia la
        // medicion (metia un corte extra de ~9 dB a 50 Hz).
        static constexpr bool enableBusCHighPass = false;
        highPassEnabled = enableBusCHighPass && bus == BusId::busC;

        if (highPassEnabled)
        {
            highPassLeft.setBypassed(false);
            highPassRight.setBypassed(false);
            highPassLeft.setHighPass(busCHighPassHz, 0.707f);
            highPassRight.setHighPass(busCHighPassHz, 0.707f);
            lastHighPassFrequency = busCHighPassHz;
        }
        else
        {
            highPassLeft.setBypassed(true);
            highPassRight.setBypassed(true);
        }

        highPassTrim.snap(1.0f);

        lastEqGainDb = 1.0e9f;
        lastHfBoostDb = 1.0e9f;
        lastMfBoostDb = 1.0e9f;
        profileLoaded = true;
    }

    void SummingDSP::setParameters(float newInputTrimDb,
        float outputGainDb) noexcept
    {
        if (!profileLoaded)
            return;

        inputGain.setTarget(decibelsToGain(newInputTrimDb));
        driveGain.setTarget(decibelsToGain(fixedDriveDb));
        outputGain.setTarget(decibelsToGain(outputGainDb));

        // Los controles creativos (EQ, crosstalk, width, drive, glue) quedan fijos
        // en los valores medidos del perfil: la UI solo expone INPUT y OUTPUT.
        // El ancho y el drive se cambian a mano en fixedStereoWidth / fixedDriveDb
        // (SummingDSP.h).
        crosstalk.setAmount(1.0f);
        stereo.setWidth(fixedStereoWidth);
        glueAmount.setTargetValue(0.0f);
        highPassTrim.setTarget(1.0f);
        applyToneIfNeeded(0.0f, 0.0f, 0.0f);
    }

    float SummingDSP::eqBandsResponseDb(float frequencyHz) const noexcept
    {
        float totalDb = 0.0f;

        for (int i = 0; i < numBands; ++i)
        {
            const auto& band = baseBands[static_cast<size_t>(i)];
            const auto coefficients = makeBandCoefficients(band, band.gainDb, currentSampleRate);
            totalDb += biquadMagnitudeDb(coefficients, frequencyHz, currentSampleRate);
        }

        return totalDb;
    }

    void SummingDSP::applyOutputGain(float* left, float* right, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const auto gain = outputGain.next();
            left[i] *= gain;
            right[i] *= gain;
        }
    }

    void SummingDSP::addNoiseFloorToBlock(float* left, float* right, int numSamples) noexcept
    {
        // Ruido blanco gaussiano (suma de 3 uniformes en [-1, 1)) escalado con
        // noiseAmplitude (ver prepare()). xorshift32: tres operaciones por muestra,
        // sin rand(), sin asignaciones y sin estado compartido entre instancias.
        for (int i = 0; i < numSamples; ++i)
        {
            auto sumLeft = 0.0f;
            auto sumRight = 0.0f;

            for (int k = 0; k < 3; ++k)  // 3 uniformes ~ gaussiano (varianzas se suman)
            {
                rngLeft ^= rngLeft << 13;
                rngLeft ^= rngLeft >> 17;
                rngLeft ^= rngLeft << 5;

                rngRight ^= rngRight << 13;
                rngRight ^= rngRight >> 17;
                rngRight ^= rngRight << 5;

                sumLeft += static_cast<float>(static_cast<std::int32_t>(rngLeft))
                    * (1.0f / 2147483648.0f);
                sumRight += static_cast<float> (static_cast<std::int32_t> (rngRight))
                    * (1.0f / 2147483648.0f);
            }

            left[i] += sumLeft * noiseAmplitude;
            right[i] += sumRight * noiseAmplitude;
        }
    }

    void SummingDSP::applyToneIfNeeded(float eqGainDb, float hfBoostDb, float mfBoostDb) noexcept
    {
        const bool changed = std::abs(eqGainDb - lastEqGainDb) > 1.0e-4f
            || std::abs(hfBoostDb - lastHfBoostDb) > 1.0e-4f
            || std::abs(mfBoostDb - lastMfBoostDb) > 1.0e-4f;

        if (!changed)
            return;

        lastEqGainDb = eqGainDb;
        lastHfBoostDb = hfBoostDb;
        lastMfBoostDb = mfBoostDb;

        eqLeft.setTuning(baseBands, numBands, overallGainDb, eqGainDb, hfBoostDb, mfBoostDb);
        eqRight.setTuning(baseBands, numBands, overallGainDb, eqGainDb, hfBoostDb, mfBoostDb);
    }

    void SummingDSP::applyVariation(BusId bus) noexcept
    {
        // Variacion determinista por busID: mismas diferencias en cada arranque.
        const auto seed = hash::forString(busIdToString(bus));

        for (int i = 0; i < numBands; ++i)
        {
            auto& band = baseBands[static_cast<size_t>(i)];
            band.gainDb += hash::bipolar(seed, i, 0.08f);
            band.q *= 1.0f + hash::bipolar(seed, 100 + i, 0.01f);
            band.q = juce::jmax(0.05f, band.q);
        }

        overallGainDb += hash::bipolar(seed, 200, 0.05f);
    }

    void SummingDSP::process(juce::AudioBuffer<float>& buffer, int startSample, int numSamples) noexcept
    {
        if (buffer.getNumChannels() < 2)
            return;

        const auto samplesAvailable = buffer.getNumSamples() - startSample;
        const auto samplesToProcess = juce::jmin(numSamples, samplesAvailable);

        if (samplesToProcess <= 0)
            return;

        auto* left = buffer.getWritePointer(0, startSample);
        auto* right = buffer.getWritePointer(1, startSample);

        // Troceado por maximumBlockSize: el scratch del bypass y los buffers del
        // oversampling nunca desbordan aunque el host entregue bloques grandes.
        const auto chunkSize = juce::jmax(1, maximumBlockSize);

        int processed = 0;

        while (processed < samplesToProcess)
        {
            const auto chunk = juce::jmin(samplesToProcess - processed, chunkSize);
            processChunk(left + processed, right + processed, chunk);
            processed += chunk;
        }
    }

    void SummingDSP::processChunk(float* left, float* right, int numSamples) noexcept
    {
        if (numSamples <= 0)
            return;

        const auto fullyDry = bypassed && dryMix.getCurrentValue() >= 1.0f;

        if (fullyDry)
        {
            // A6: al entrar en bypass total se limpia la cadena humeda una sola
            // vez, para que al reactivar PWR arranque sin el estado viejo.
            if (!wetStateResetWhileDry)
            {
                resetWetState();
                wetStateResetWhileDry = true;
            }

            // Fundido terminado: se puede saltar el trabajo pesado (biquads,
            // waveshaper, crosstalk, glue). El delay SIGUE alimentandose para
            // que la senal seca salga con el retardo correcto.
            dryMix.skip(numSamples);
            outputDelayedDryOnly(left, right, numSamples);
            return;
        }

        // Hay procesado (o crossfade) en este bloque: la cadena humeda esta viva.
        wetStateResetWhileDry = false;

        const auto scratchReady = static_cast<int> (dryScratchLeft.size()) >= numSamples
            && static_cast<int> (dryScratchRight.size()) >= numSamples;

        if (!scratchReady)
        {
            // Salvaguarda: sin scratch (prepare pendiente) no hay crossfade.
            processWetBlock(left, right, numSamples);
            return;
        }

        // Copia seca: el crossfade necesita la entrada original del bloque antes
        // de que la cadena procese in-place.
        auto* dryLeft = dryScratchLeft.data();
        auto* dryRight = dryScratchRight.data();

        for (int i = 0; i < numSamples; ++i)
        {
            dryLeft[i] = left[i];
            dryRight[i] = right[i];
        }

        processWetBlock(left, right, numSamples);
        mixWithDelayedDry(left, right, dryLeft, dryRight, numSamples);
    }

    void SummingDSP::mixWithDelayedDry(float* wetLeft, float* wetRight,
        const float* dryLeft, const float* dryRight,
        int numSamples) noexcept
    {
        const auto useDelay = dryDelaySamples > 0;

        for (int i = 0; i < numSamples; ++i)
        {
            auto drySampleLeft = dryLeft[i];
            auto drySampleRight = dryRight[i];

            if (useDelay)
            {
                dryDelayLeft.pushSample(0, drySampleLeft);
                dryDelayRight.pushSample(0, drySampleRight);

                drySampleLeft = dryDelayLeft.popSample(0);
                drySampleRight = dryDelayRight.popSample(0);
            }

            // mix: 0 = solo procesado, 1 = solo seco.
            const auto mix = dryMix.getNextValue();
            const auto wetGain = 1.0f - mix;

            wetLeft[i] = wetLeft[i] * wetGain + drySampleLeft * mix;
            wetRight[i] = wetRight[i] * wetGain + drySampleRight * mix;
        }
    }

    void SummingDSP::outputDelayedDryOnly(float* left, float* right, int numSamples) noexcept
    {
        if (dryDelaySamples <= 0)
            return; // sin latencia de cadena: la entrada ya es la salida seca

        for (int i = 0; i < numSamples; ++i)
        {
            const auto dryLeft = left[i];
            const auto dryRight = right[i];

            dryDelayLeft.pushSample(0, dryLeft);
            dryDelayRight.pushSample(0, dryRight);

            left[i] = dryDelayLeft.popSample(0);
            right[i] = dryDelayRight.popSample(0);
        }
    }

    void SummingDSP::processWetBlock(float* left, float* right, int samplesToProcess) noexcept
    {
        // Sin datos de calibracion: passthrough atravesando la MISMA region
        // sobremuestreada, para que la latencia real coincida exactamente con la
        // reportada al host. El waveshaper sin curva y el glue sin soft-clip no
        // alteran la senal; el oversampling sigue haciendo su subida/bajada.
        if (!profileLoaded)
        {
            processNonlinearRegion(left, right, samplesToProcess, 1.0f, 0.0f, 1.0f);

            // DC blocker (5 Hz) antes del output gain.
            for (int i = 0; i < samplesToProcess; ++i)
                dcBlocker.process(left[i], right[i]);

            applyOutputGain(left, right, samplesToProcess);

            if (isNoiseFloorActive())
                addNoiseFloorToBlock(left, right, samplesToProcess);

            return;
        }

        const auto summingGain = decibelsToGain(summingGainDb);

        // Paso 1: Input trim + HP + EQ (sample-by-sample, lineales, tasa base)
        for (int i = 0; i < samplesToProcess; ++i)
        {
            // INPUT suavizado (20 ms, exponencial): sincronizado con OUTPUT.
            const auto inputTrim = inputGain.next();
            auto leftSample = left[i] * inputTrim;
            auto rightSample = right[i] * inputTrim;

            if (highPassEnabled)
            {
                const auto trim = highPassTrim.next();
                leftSample = highPassLeft.processSample(leftSample) * trim;
                rightSample = highPassRight.processSample(rightSample) * trim;
            }

            left[i] = eqLeft.processSample(leftSample);
            right[i] = eqRight.processSample(rightSample);
        }

        // El drive se aplica una vez por bloque: valor actual + avance de rampa.
        const auto drive = driveGain.current();
        driveGain.skip(samplesToProcess);

        // Glue: corre siempre (aunque el modo no sea Mix Bus) para que la
        // latencia sea identica en todos los modos.
        const auto glue = glueAmount.getCurrentValue();
        glueAmount.skip(samplesToProcess);

        // Pasos 2-4: UNA sola region sobremuestreada.
        //   Waveshaper -> Crosstalk -> Stereo M/S -> Glue/Summing
        // Fuera del Mix Bus no hay soft-clip y la ganancia de suma es 1.
        processNonlinearRegion(left, right, samplesToProcess,
            drive,
            summingEnabled ? glue : 0.0f,
            summingEnabled ? summingGain : 1.0f);

        // DC blocker (5 Hz, 1 polo) ANTES del output gain: el knob OUTPUT
        // controla la senal ya limpia de DC.
        for (int i = 0; i < samplesToProcess; ++i)
            dcBlocker.process(left[i], right[i]);

        // Correccion de canales (magnitud + fase L/R del original).
        // Va DESPUES del DC blocker y ANTES del OUTPUT para no alterar la
        // calibracion del DRIVE y el nivel de entrada del waveshaper.
        if (channelMatch.isActive())
            channelMatch.process(left, right, samplesToProcess);

        // Paso 5: OUTPUT (ganancia de salida suavizada).
        applyOutputGain(left, right, samplesToProcess);

        // Piso de ruido blanco opcional (PRUEBA). Va DESPUES del OUTPUT para
        // que sea un piso fijo, independiente de la ganancia del knob, igual
        // que el piso de E1.
        if (isNoiseFloorActive())
            addNoiseFloorToBlock(left, right, samplesToProcess);
    }
}