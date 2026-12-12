#include "PluginProcessor.h"

#include "PluginEditor.h"
#include "Utils/JSONLoader.h"

#include <cmath>

namespace
{
    constexpr int parameterVersion = 1;

    juce::NormalisableRange<float> makeRange(float minimum, float maximum, float interval = 0.0f)
    {
        juce::NormalisableRange<float> range(minimum, maximum);

        if (interval > 0.0f)
            range.interval = interval;

        return range;
    }
}

SummingAudioProcessor::SummingAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
    apvts(*this, nullptr, "PARAMETERS", createParameterLayout())
{
    manager = &summing::GlobalParameterManager::getInstance();

    cacheParameterValues();

    for (const auto* parameterID : summing::ParameterLink::globalIds)
        apvts.addParameterListener(parameterID, this);

    apvts.addParameterListener("mode_selector", this);

    const auto initialMode = juce::jlimit(0, summing::numBuses - 1,
        static_cast<int> (apvts.getRawParameterValue("mode_selector")->load()));
    modeIndex.store(initialMode, std::memory_order_relaxed);
    pendingModeIndex.store(initialMode, std::memory_order_relaxed);

    registerWithBus(busForModeIndex(initialMode));

    startTimerHz(10);
}

SummingAudioProcessor::~SummingAudioProcessor()
{
    stopTimer();

    for (const auto* parameterID : summing::ParameterLink::globalIds)
        apvts.removeParameterListener(parameterID, this);

    apvts.removeParameterListener("mode_selector", this);

    unregisterFromBus();
}

void SummingAudioProcessor::cacheParameterValues()
{
    driveValue = apvts.getRawParameterValue("drive");
    inputTrimValue = apvts.getRawParameterValue("input_trim");
    outputGainValue = apvts.getRawParameterValue("output_gain");

    // PWR: encendido/apagado global compartido (AudioParameterBool -> 0.0 / 1.0).
    // 1 = encendido (procesando), 0 = apagado (bypass interno).
    globalPowerValue = apvts.getRawParameterValue("global_power");

    // Se conservan cacheados aunque el DSP ya no los use: siguen existiendo en el
    // APVTS por compatibilidad de presets/automatizacion.
    eqGainValue = apvts.getRawParameterValue("eq_gain");
    hfBoostValue = apvts.getRawParameterValue("hf_boost");
    mfBoostValue = apvts.getRawParameterValue("mf_boost");
    crosstalkValue = apvts.getRawParameterValue("crosstalk");
    widthValue = apvts.getRawParameterValue("width");
    glueValue = apvts.getRawParameterValue("mixbus_glue");
    hpFrequencyValue = apvts.getRawParameterValue("busC_hp_freq");
    hpGainValue = apvts.getRawParameterValue("busC_hp_gain");
}

void SummingAudioProcessor::registerWithBus(summing::BusId bus)
{
    currentBus.store(bus, std::memory_order_relaxed);

    if (manager != nullptr)
        manager->addListener(bus, this);
}

void SummingAudioProcessor::unregisterFromBus()
{
    if (manager != nullptr)
        manager->removeListener(this);
}

summing::BusId SummingAudioProcessor::busForModeIndex(int index) noexcept
{
    return summing::busIdFromIndex(index);
}

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout SummingAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    const auto addFloat = [&layout](const char* parameterID,
        const char* parameterName,
        float minimum,
        float maximum,
        float defaultValue,
        const char* suffix)
        {
            auto attributes = juce::AudioParameterFloatAttributes().withLabel(suffix);

            // Un parametro con interval = 0 hace que JUCE muestre SIETE decimales
            // ("-3.0000000") en la automatizacion del host y en los knobs. Se fija un
            // formateo de 1 decimal (2 solo si el valor tiene centesimas).
            if (juce::String(suffix) == "dB")
            {
                attributes = attributes.withStringFromValueFunction([](float value, int length)
                    {
                        const auto text = summing::dbText(static_cast<double> (value));
                        return length > 0 ? text.substring(0, length) : text;
                    });
            }

            layout.add(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{ parameterID, parameterVersion },
                parameterName,
                makeRange(minimum, maximum),
                defaultValue,
                attributes));
        };

    // Parametros de nivel. IMPORTANTE (2026-11-17): INPUT / DRIVE / OUTPUT
    // ya NO se sincronizan entre instancias (ParameterLink::isShared = false).
    //   - Mix Bus: los tres knobs actuan solo sobre esa instancia.
    //   - Bus A-D: el DSP los fuerza a 0 dB (valores medidos) y sus knobs
    //     estan ocultos. Mas adelante tendran sus propios faders locales.
    // Rangos bipolares: el cero queda en el centro del recorrido y es el neutro.
    // El resto se conserva en el APVTS por compatibilidad de presets y
    // automatizacion, pero el DSP los ignora (usa los valores medidos).
    // DRIVE y WIDTH ya no tienen knob: el DSP usa constantes fijas
    // (SummingDSP::fixedDriveDb / fixedStereoWidth). Se dejan en el APVTS como
    // eq_gain, crosstalk, etc.: ignorados, para no romper IDs de estados viejos.
    addFloat("input_trim", "Input", -24.0f, 24.0f, 0.0f, "dB");
    addFloat("drive", "Drive", -24.0f, 24.0f, 0.0f, "dB");
    addFloat("output_gain", "Output", -24.0f, 24.0f, 0.0f, "dB");
    addFloat("eq_gain", "EQ Gain", -12.0f, 12.0f, 0.0f, "dB");
    addFloat("hf_boost", "HF Boost", -12.0f, 12.0f, 0.0f, "dB");
    addFloat("mf_boost", "MF Boost", -12.0f, 12.0f, 0.0f, "dB");
    addFloat("crosstalk", "Crosstalk", -1.0f, 1.0f, 0.0f, "");
    addFloat("width", "Width", -1.0f, 1.0f, 0.0f, "");
    addFloat("mixbus_glue", "Mixbus Glue", 0.0f, 1.0f, 0.0f, "");

    // PWR: encendido global. true = procesando; false = bypass interno.
    // Se sincroniza entre instancias como el resto de parametros globales
    // (ParameterLink::globalIds). El default es true: al insertar el plugin la
    // cadena trabaja, igual que antes de existir este control.
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ "global_power", parameterVersion },
        "PWR",
        true));

    // Parametros locales (solo afectan a la instancia actual).
    addFloat("busC_hp_freq", "Bus C HP Freq", 20.0f, 500.0f, 80.0f, "Hz");
    addFloat("busC_hp_gain", "Bus C HP Gain", -12.0f, 12.0f, 0.0f, "dB");

    juce::StringArray modeChoices{ "Bus A", "Bus B", "Bus C", "Bus D", "Mix Bus" };

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ "mode_selector", parameterVersion },
        "Mode",
        modeChoices,
        4));   // por defecto "Mix Bus" (indice 4) al insertar el plugin

    return layout;
}

//==============================================================================
void SummingAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    currentBlockSize = juce::jmax(1, samplesPerBlock);

    analysis = {};
    analysisLoaded.store(summing::JSONLoader::loadBundle(analysis), std::memory_order_relaxed);

    const auto multiplier = oversamplingMultiplierForIndex(lastOversamplingIdx);

    int latencyToReport = 0;

    {
        // El host ya detuvo el audio, pero el lock deja el cambio coherente con
        // un processBlock en vuelo (try-lock: ese bloque sale seco).
        const juce::SpinLock::ScopedLockType guard(processingConfigLock);

        for (auto& chain : chains)
            chain.prepare(currentSampleRate, currentBlockSize, multiplier);

        // El interruptor del piso de ruido sobrevive a prepareToPlay y a los
        // cambios de oversampling: se reaplica aqui (el rol de cada bus lo fija
        // loadProfile() y no depende de este valor).
        for (auto& chain : chains)
            chain.setNoiseFloorEnabled(noiseFloorEnabled);

        for (int i = 0; i < summing::numBuses; ++i)
        {
            const auto& mode = analysis.modes[static_cast<size_t>(i)];

            if (mode.loaded)
                chains[static_cast<size_t>(i)].loadProfile(mode, static_cast<summing::BusId>(i));
        }

        currentOversamplingMultiplier.store(multiplier, std::memory_order_relaxed);
        latencyToReport = chainLatencySamples();

        // A partir de aqui las cadenas existen y setOversamplingMode() puede
        // reconstruirlas; hasta ahora solo se guardaba el indice elegido.
        prepared.store(true, std::memory_order_release);
    }

    // La latencia de la region sobremuestreada es identica en los cinco modos,
    // asi que se reporta al host para que compense el PDC. Con Off es 0.
    // Nombre local distinto de 'latencySamples' (miembro privado de
    // juce::AudioProcessor) para no disparar C4458.
    setLatencySamples(latencyToReport);

    // Si el ajuste cambio mientras se preparaba (p. ej. desde la GUI), aplicarlo
    // ahora que las cadenas existen. setOversamplingMode() sale sin hacer nada
    // cuando el factor ya coincide.
    if (oversamplingMultiplierForIndex(lastOversamplingIdx)
        != currentOversamplingMultiplier.load(std::memory_order_relaxed))
        setOversamplingMode(lastOversamplingIdx);

    // Medicion estandar ASaudio a cero al preparar.
    inputLevels.prepare(currentSampleRate);
    outputLevels.prepare(currentSampleRate);
}

int SummingAudioProcessor::oversamplingMultiplierForIndex(int index) noexcept
{
    switch (index)
    {
    case 0:  return 1;   // Off
    case 2:  return 4;   // 4x
    case 3:  return 8;   // 8x
    default: return 2;   // 2x (valor por defecto)
    }
}

int SummingAudioProcessor::chainLatencySamples() const noexcept
{
    float maxChainLatency = 0.0f;

    for (const auto& chain : chains)
        maxChainLatency = juce::jmax(maxChainLatency, chain.getProcessingLatency());

    return juce::jmax(0, static_cast<int> (std::lround(maxChainLatency)));
}

void SummingAudioProcessor::setOversamplingMode(int newOversamplingIdx)
{
    const auto clamped = juce::jlimit(0, 3, newOversamplingIdx);
    lastOversamplingIdx = clamped;

    const auto multiplier = oversamplingMultiplierForIndex(clamped);

    // Antes de prepareToPlay no hay cadenas que reconstruir: prepareToPlay lee
    // lastOversamplingIdx y prepara directamente con el factor correcto.
    if (!prepared.load(std::memory_order_acquire))
    {
        currentOversamplingMultiplier.store(multiplier, std::memory_order_relaxed);
        return;
    }

    if (multiplier == currentOversamplingMultiplier.load(std::memory_order_relaxed))
        return;

    // Reconstruir el oversampler reserva memoria: nunca en el hilo de audio.
    // Se pide al host que suspenda y, ademas, processBlock usa try-lock: si
    // llega un bloque durante el cambio, sale seco en lugar de leer una cadena
    // a medio construir.
    suspendProcessing(true);

    int latencyToReport = 0;

    {
        const juce::SpinLock::ScopedLockType guard(processingConfigLock);

        for (auto& chain : chains)
            chain.setOversamplingMultiplier(multiplier);

        currentOversamplingMultiplier.store(multiplier, std::memory_order_relaxed);
        latencyToReport = chainLatencySamples();
    }

    // Fuera del lock: el host puede reaccionar al cambio de latencia.
    setLatencySamples(latencyToReport);

    // El contenido anterior del medidor ya no corresponde al nuevo camino.
    inputLevels.reset();
    outputLevels.reset();

    suspendProcessing(false);
}

void SummingAudioProcessor::setOversamplingModeShared(int newOversamplingIdx)
{
    setOversamplingMode(newOversamplingIdx);

    if (manager != nullptr)
        manager->notifyChange(currentBus.load(std::memory_order_relaxed),
            summing::GlobalParamId::oversampling,
            static_cast<float> (lastOversamplingIdx));
}

void SummingAudioProcessor::setMeterModeShared(int newMeterMode)
{
    meterMode = juce::jlimit(0, 2, newMeterMode);

    if (manager != nullptr)
        manager->notifyChange(currentBus.load(std::memory_order_relaxed),
            summing::GlobalParamId::meterMode,
            static_cast<float> (meterMode));
}

void SummingAudioProcessor::setThemeShared(int newThemeIndex)
{
    lastThemeIdx = juce::jlimit(0, 1, newThemeIndex);

    if (manager != nullptr)
        manager->notifyChange(currentBus.load(std::memory_order_relaxed),
            summing::GlobalParamId::theme,
            static_cast<float> (lastThemeIdx));
}

void SummingAudioProcessor::setNoiseFloorEnabled(bool shouldEnable)
{
    noiseFloorEnabled = shouldEnable;

    // Solo escribe un atomic en cada cadena: no reserva memoria, no toca el
    // estado del DSP y no hace falta suspender el procesado. Se aplica a las
    // cinco cadenas; Mix Bus sigue sin sumar ruido por su rol.
    for (auto& chain : chains)
        chain.setNoiseFloorEnabled(shouldEnable);
}

void SummingAudioProcessor::setNoiseFloorEnabledShared(bool shouldEnable)
{
    setNoiseFloorEnabled(shouldEnable);

    if (manager != nullptr)
        manager->notifyChange(currentBus.load(std::memory_order_relaxed),
            summing::GlobalParamId::noiseFloor,
            shouldEnable ? 1.0f : 0.0f);
}

void SummingAudioProcessor::releaseResources()
{
    // Sin audio en vuelo por contrato, pero el lock evita carreras con un
    // processBlock rezagado mientras el host reconfigura.
    const juce::SpinLock::ScopedLockType guard(processingConfigLock);

    for (auto& chain : chains)
        chain.reset();

    // Las cadenas quedan sin preparar: un cambio de oversampling posterior solo
    // guardara el indice y prepareToPlay lo aplicara.
    prepared.store(false, std::memory_order_release);

    // VU metros a cero al liberar recursos.
    inputLevels.reset();
    outputLevels.reset();
}

void SummingAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    // Cuando el host hace bypass, se llama a este metodo en lugar de processBlock.
    // Reseteamos la cadena activa para que al volver a activarse no haya click
    // por estados viejos en biquads/oversamplers/smoothers.
    // SummingDSP::reset() tambien limpia el delay del camino seco del bypass
    // interno y deja el fundido en su valor objetivo (sin rampa pendiente).
    // try-lock: si el hilo de mensajes esta reconstruyendo el oversampling, no se
    // toca la cadena (se resetea en el siguiente bloque).
    const juce::SpinLock::ScopedTryLockType configGuard(processingConfigLock);

    if (configGuard.isLocked())
    {
        const auto chainIndex = static_cast<size_t> (juce::jlimit(0, summing::numBuses - 1,
            modeIndex.load(std::memory_order_relaxed)));
        chains[chainIndex].reset();
    }

    // VU metros a cero mientras el plugin esta en bypass.
    inputLevels.reset();
    outputLevels.reset();

    // Passthrough limpio (el host suele hacer esto por su cuenta, pero por si acaso).
    // 'buffer' no se toca a proposito: el host ya entrega la senal seca (C4100).
    juce::ignoreUnused(buffer, midiMessages);
}

bool SummingAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void SummingAudioProcessor::readParametersForBlock() noexcept
{
    const auto index = static_cast<size_t> (juce::jlimit(0, summing::numBuses - 1,
        modeIndex.load(std::memory_order_relaxed)));
    auto& chain = chains[index];

    // PWR: encendido (1) = procesando; apagado (0) = bypass interno con latencia
    // constante (fundido de 20 ms). No cambia la latencia reportada al host, asi
    // que el PDC sigue siendo valido. Se aplica siempre, tambien sin perfil cargado.
    const auto powered = globalPowerValue != nullptr
        && globalPowerValue->load(std::memory_order_relaxed) >= 0.5f;

    chain.setBypassed(!powered);

    if (!chain.isProfileLoaded())
        return;

    // Solo dos controles activos (INPUT y OUTPUT). El resto queda fijo en los
    // valores medidos dentro de SummingDSP::setParameters (crosstalk calibrado,
    // drive y width en constantes, glue 0, EQ medida del perfil): no se leen del
    // APVTS.
    float inputTrimDb = 0.0f, outputGainDb = 0.0f;
    currentGains(inputTrimDb, outputGainDb);

    // GAIN COMP: el DSP resta INPUT a la ganancia de salida (el knob OUTPUT no
    // se mueve). INPUT y OUTPUT salen de la misma lectura, asi que el cambio es
    // simultaneo; el DSP los suaviza con rampas multiplicativas identicas.
    if (gainCompensation.load(std::memory_order_relaxed))
        outputGainDb -= inputTrimDb;

    chain.setParameters(inputTrimDb, outputGainDb);
}

void SummingAudioProcessor::currentGains(float& inputTrimDb,
    float& outputGainDb) const noexcept
{
    inputTrimDb = 0.0f;
    outputGainDb = 0.0f;

    // Los buses A-D corren siempre con los valores medidos por defecto (0 dB):
    // sus knobs estan ocultos y no deben verse afectados por el Mix Bus.
    const auto bus = busForModeIndex(modeIndex.load(std::memory_order_relaxed));

    if (bus != summing::BusId::mixBus)
        return;

    if (inputTrimValue != nullptr)
        inputTrimDb = inputTrimValue->load(std::memory_order_relaxed);

    if (outputGainValue != nullptr)
        outputGainDb = outputGainValue->load(std::memory_order_relaxed);
}

void SummingAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& /*midiMessages*/)
{
    juce::ScopedNoDenormals noDenormals;

    const auto numSamples = buffer.getNumSamples();

    for (int channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel)
        buffer.clear(channel, 0, numSamples);

    if (numSamples <= 0 || buffer.getNumChannels() < 2)
        return;

    // Si el hilo de mensajes esta reconstruyendo el oversampling, este bloque
    // sale seco (el buffer ya tiene la entrada intacta). Dura un bloque como
    // mucho, y solo cuando el usuario cambia Off/2x/4x/8x en Settings.
    const juce::SpinLock::ScopedTryLockType configGuard(processingConfigLock);

    if (!configGuard.isLocked())
        return;

    readParametersForBlock();

    //------------------------------------------------------------------
    // VU INPUT: nivel DESPUES del INPUT gain, ANTES de la cadena DSP.
    // El input trim se aplica dentro de la cadena DSP como primer paso.
    // Como es un ganancia pura, el RMS post-trim = RMS pre-DSP * inputTrimLinear.
    updateVuInput(buffer);

    const auto chainIndex = static_cast<size_t> (juce::jlimit(0, summing::numBuses - 1,
        modeIndex.load(std::memory_order_relaxed)));
    chains[chainIndex].process(buffer, 0, numSamples);

    // VU OUTPUT: nivel DESPUES del OUTPUT gain (y DC blocker), FIN de la cadena.
    updateVuOutput(buffer);
}

void SummingAudioProcessor::updateVuInput(const juce::AudioBuffer<float>& buffer) noexcept
{
    // VU INPUT: nivel DESPUES del gain INPUT (que la cadena DSP aplica al
    // principio) y ANTES del procesado. En Bus A-D el input efectivo es 0 dB.
    float inputTrimDb = 0.0f, outputGainDb = 0.0f;
    currentGains(inputTrimDb, outputGainDb);
    juce::ignoreUnused(outputGainDb);

    auto inputGain = juce::Decibels::decibelsToGain(inputTrimDb);

    // Sin perfil cargado la cadena no aplica el trim (passthrough): el VU
    // debe medir la senal tal como entra.
    const auto index = static_cast<size_t> (juce::jlimit(0, summing::numBuses - 1,
        modeIndex.load(std::memory_order_relaxed)));
    if (!chains[index].isProfileLoaded())
        inputGain = 1.0f;

    // Medicion estandar ASaudio (ASLevelDetector): igual en todos los plugins.
    inputLevels.process(buffer.getArrayOfReadPointers(), buffer.getNumChannels(), buffer.getNumSamples(), inputGain);
}

void SummingAudioProcessor::updateVuOutput(const juce::AudioBuffer<float>& buffer) noexcept
{
    // VU OUTPUT: nivel al final de la cadena (ya con OUTPUT gain y DC blocker).
    outputLevels.process(buffer.getArrayOfReadPointers(), buffer.getNumChannels(), buffer.getNumSamples());
}

//==============================================================================
void SummingAudioProcessor::parameterChanged(const juce::String& parameterID, float newValue)
{
    if (parameterID == "mode_selector")
    {
        const auto newMode = juce::jlimit(0, summing::numBuses - 1,
            static_cast<int> (std::lround(newValue)));
        modeIndex.store(newMode, std::memory_order_relaxed);
        pendingModeIndex.store(newMode, std::memory_order_relaxed);
        return;
    }

    if (applyingRemoteChange.load(std::memory_order_acquire))
        return;

    const auto globalParameter = summing::ParameterLink::toGlobal(parameterID);

    if (globalParameter == summing::GlobalParamId::count || manager == nullptr)
        return;

    // INPUT / DRIVE / OUTPUT son locales: no se propagan a otras instancias.
    if (!summing::ParameterLink::isShared(globalParameter))
        return;

    manager->notifyChange(currentBus.load(std::memory_order_relaxed), globalParameter, newValue);
}

void SummingAudioProcessor::globalParameterChanged(summing::GlobalParamId parameter, float value)
{
    // Los parametros locales nunca deben llegar por esta via.
    if (!summing::ParameterLink::isShared(parameter))
        return;

    // Ajustes de UI compartidos: no son parametros del APVTS, se aplican aqui.
    switch (parameter)
    {
    case summing::GlobalParamId::oversampling:
        setOversamplingMode(static_cast<int> (std::lround(value)));
        return;

    case summing::GlobalParamId::meterMode:
        meterMode = juce::jlimit(0, 2, static_cast<int> (std::lround(value)));
        return;

    case summing::GlobalParamId::theme:
        lastThemeIdx = juce::jlimit(0, 1, static_cast<int> (std::lround(value)));
        return;

    case summing::GlobalParamId::noiseFloor:
        // Piso de ruido compartido: se aplica localmente SIN reenviarlo
        // (setNoiseFloorEnabled no notifica), asi no hay rebote entre instancias.
        setNoiseFloorEnabled(value >= 0.5f);
        return;

    default:
        break;
    }

    applyRemoteParameter(parameter, value);
}

void SummingAudioProcessor::activeBusesChanged(std::uint32_t /*mask*/)
{
    // La GUI consulta el estado activo mediante BusRegistry / timer del editor.
}

void SummingAudioProcessor::applyRemoteParameter(summing::GlobalParamId parameter, float value)
{
    auto* rawParameter = apvts.getParameter(summing::ParameterLink::localIdFor(parameter));

    if (auto* rangedParameter = dynamic_cast<juce::RangedAudioParameter*> (rawParameter))
    {
        const auto normalised = rangedParameter->convertTo0to1(value);

        if (std::abs(rangedParameter->getValue() - normalised) < 1.0e-6f)
            return;

        applyingRemoteChange.store(true, std::memory_order_release);
        rangedParameter->setValueNotifyingHost(normalised);
        applyingRemoteChange.store(false, std::memory_order_release);
    }
}

void SummingAudioProcessor::timerCallback()
{
    const auto wantedMode = pendingModeIndex.load(std::memory_order_relaxed);
    const auto registeredBus = static_cast<int> (currentBus.load(std::memory_order_relaxed));

    if (wantedMode != registeredBus)
    {
        unregisterFromBus();
        registerWithBus(busForModeIndex(wantedMode));
    }
}

//==============================================================================
void SummingAudioProcessor::requestBusChange(int newModeIndex)
{
    if (auto* rawParameter = apvts.getParameter("mode_selector"))
    {
        if (auto* rangedParameter = dynamic_cast<juce::RangedAudioParameter*> (rawParameter))
        {
            const auto clamped = juce::jlimit(0, summing::numBuses - 1, newModeIndex);
            rangedParameter->setValueNotifyingHost(rangedParameter->convertTo0to1(static_cast<float> (clamped)));
        }
    }
}

juce::String SummingAudioProcessor::getCurrentBusName() const
{
    return juce::String(summing::busIdToString(getCurrentBus()));
}

//==============================================================================
juce::AudioProcessorEditor* SummingAudioProcessor::createEditor()
{
    return new SummingAudioProcessorEditor(*this);
}

void SummingAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();

    // UI settings ValueTree (no automatizable, solo persistencia de editor).
    juce::ValueTree uiState("UI_STATE");
    uiState.setProperty("windowScale", static_cast<double> (lastWindowScale), nullptr);
    uiState.setProperty("scopeStyle", lastScopeStyle, nullptr);
    uiState.setProperty("theme", lastThemeIdx, nullptr);
    uiState.setProperty("oversampling", lastOversamplingIdx, nullptr);
    uiState.setProperty("meterMode", meterMode, nullptr);
    uiState.setProperty("gainComp", gainCompensation ? 1 : 0, nullptr);
    uiState.setProperty("noiseFloorOn", noiseFloorEnabled ? 1 : 0, nullptr);

    // Crear XML combinado con APVTS + UI_STATE.
    auto xml = std::make_unique<juce::XmlElement>("PLUGIN_STATE");

    if (auto apvtsXml = state.createXml())
        xml->addChildElement(apvtsXml.release());

    if (auto uiXml = uiState.createXml())
        xml->addChildElement(uiXml.release());

    copyXmlToBinary(*xml, destData);
}

void SummingAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));

    if (xml != nullptr && xml->hasTagName("PLUGIN_STATE"))
    {
        // Restaurar APVTS.
        for (auto* child : xml->getChildIterator())
        {
            if (child->hasTagName(apvts.state.getType()))
            {
                apvts.replaceState(juce::ValueTree::fromXml(*child));
                break;
            }
        }

        // Restaurar UI_STATE.
        for (auto* child : xml->getChildIterator())
        {
            if (child->hasTagName("UI_STATE"))
            {
                lastWindowScale = static_cast<float> (child->getDoubleAttribute("windowScale", 1.0));
                lastScopeStyle = child->getIntAttribute("scopeStyle", 0);
                lastThemeIdx = child->getIntAttribute("theme", 0);
                lastOversamplingIdx = juce::jlimit(0, 3, child->getIntAttribute("oversampling", 2));
                meterMode = juce::jlimit(0, 2, child->getIntAttribute("meterMode", 1));
                gainCompensation = child->getIntAttribute("gainComp", 1) != 0;
                // Clave nueva ("noiseFloorOn", por defecto ENCENDIDO): la vieja
                // "noiseFloor" guardaba 0 en todos los estados anteriores y los
                // habria restaurado con el ruido apagado.
                noiseFloorEnabled = child->getIntAttribute("noiseFloorOn", 1) != 0;
                break;
            }
        }
    }
    else if (xml != nullptr && xml->hasTagName(apvts.state.getType()))
    {
        // Compatibilidad con estado antiguo (solo APVTS).
        apvts.replaceState(juce::ValueTree::fromXml(*xml));
    }

    if (auto* modeParameter = apvts.getRawParameterValue("mode_selector"))
    {
        const auto index = juce::jlimit(0, summing::numBuses - 1,
            static_cast<int> (modeParameter->load()));
        modeIndex.store(index, std::memory_order_relaxed);
        pendingModeIndex.store(index, std::memory_order_relaxed);
    }

    // Aplicar el ajuste de oversampling restaurado. Si el host aun no ha llamado
    // a prepareToPlay, las cadenas se reconstruyen en esa llamada igualmente.
    setOversamplingMode(lastOversamplingIdx);

    // Piso de ruido: se reaplica desde el estado restaurado (sin avisar a las
    // demas instancias: cada una restaura el suyo).
    setNoiseFloorEnabled(noiseFloorEnabled);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SummingAudioProcessor();
}