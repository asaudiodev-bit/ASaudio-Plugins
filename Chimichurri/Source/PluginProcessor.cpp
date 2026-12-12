#include "PluginProcessor.h"
#include "PluginEditor.h"

//==============================================================================
namespace
{
    constexpr float kMinDriveDb = -6.0f;
    constexpr float kMaxDriveDb = 36.0f;
    constexpr float kMinToneDb = -12.0f;
    constexpr float kMaxToneDb = 12.0f;
    constexpr float kMinLowCutHz = 20.0f;
    constexpr float kMaxLowCutHz = 500.0f;
    constexpr float kMinOutputDb = -36.0f;
    constexpr float kMaxOutputDb = 24.0f;
    constexpr float kMinHeadroomDb = -24.0f;
    constexpr float kMaxHeadroomDb = 24.0f;
}

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout ChimirriquiAudioProcessor::createParameterLayout()
{
    using namespace juce;

    AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add(std::make_unique<AudioParameterChoice>(
        ParameterID{ "mode", 1 },
        "Mode",
        StringArray{ "Perejil", "Oregano", "Pimenton", "Ajo", "Aji" },
        0));

    // SAL es bipolar: -6 dB atenua y +36 dB empuja la saturacion.
    // El 0 dB NO queda en el centro del knob (12 hs), sino a las ~10 hs.
    // Con 11 marcas, la 4.a de izquierda a derecha esta en proporcion 0.30
    // (angulo -54), asi que el 0 dB cae exactamente sobre esa marca.
    // Usamos NormalisableRange con mapeo personalizado (lambdas reciben start, end, value).
    using Remap = juce::NormalisableRange<float>::ValueRemapFunction;

    Remap from0to1 = [](float /*start*/, float /*end*/, float norm) -> float
        {
            // norm (0..1) -> value (dB)
            // 0..0.30 -> -6..0 dB ; 0.30..1 -> 0..+36 dB
            if (norm <= 0.30f)
                return -6.0f + (norm / 0.30f) * 6.0f;
            else
                return ((norm - 0.30f) / 0.70f) * 36.0f;
        };

    Remap to0to1 = [](float /*start*/, float /*end*/, float value) -> float
        {
            // value (dB) -> norm (0..1)
            if (value <= 0.0f)
                return (value + 6.0f) / 6.0f * 0.30f;
            else
                return 0.30f + (value / 36.0f) * 0.70f;
        };

    Remap snap = [](float start, float end, float value) -> float
        {
            return juce::jlimit(start, end, value);
        };

    NormalisableRange<float> driveRange(kMinDriveDb, kMaxDriveDb, from0to1, to0to1, snap);

    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "drive", 1 },
        "Sal",
        driveRange,
        0.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(v > 0.0f ? "+" : "") + String(v, 1) + " dB"; })));

    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "character", 1 },
        "Laurel",
        NormalisableRange<float>(-1.0f, 1.0f, 0.001f),
        0.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(v, 2); })));

    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "tone", 1 },
        "Aceite/Vinagre",
        NormalisableRange<float>(kMinToneDb, kMaxToneDb, 0.01f),
        0.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(v > 0.0f ? "+" : "") + String(v, 1) + " dB"; })));

    // Low Cut: 20 Hz = off. De 20 a 500 Hz con recorrido logaritmico para que
    // el arranque sea suave: 21 Hz queda pegado al minimo, sin salto en el knob.
    NormalisableRange<float> lowCutRange(
        kMinLowCutHz, kMaxLowCutHz,
        [](float, float, float normalised)
        {
            return kMinLowCutHz * std::pow(kMaxLowCutHz / kMinLowCutHz, normalised);
        },
        [](float, float, float value)
        {
            return std::log(juce::jmax(value, kMinLowCutHz) / kMinLowCutHz)
                / std::log(kMaxLowCutHz / kMinLowCutHz);
        },
        [](float, float, float value)
        {
            return std::round(value);   // pasos de 1 Hz
        });

    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "lowcut", 1 },
        "Filtro",
        lowCutRange,
        20.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return v <= 20.0f ? "off" : String(roundToInt(v)) + " Hz"; })));

    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "mix", 1 },
        "Chimi",
        NormalisableRange<float>(0.0f, 100.0f, 0.1f),
        100.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(roundToInt(v)) + " %"; })));

    // El 0 dB queda en el centro del recorrido del knob (detente bipolar).
    auto outputRange = NormalisableRange<float>(kMinOutputDb, kMaxOutputDb, 0.01f);
    outputRange.setSkewForCentre(0.0f);

    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "output", 1 },
        "Output",
        outputRange,
        0.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(v > 0.0f ? "+" : "") + String(v, 1) + " dB"; })));

    layout.add(std::make_unique<AudioParameterBool>(
        ParameterID{ "gaincomp", 1 },
        "LINK",
        true));

    // PWR: encendido = procesa; apagado = bypass limpio (mantiene la latencia).
    layout.add(std::make_unique<AudioParameterBool>(
        ParameterID{ "power", 1 },
        "PWR",
        true));

    // HEADROOM: nivel de calibracion de referencia. Es el nivel de entrada al
    // que la curva de saturacion se recorre completa:
    //    0 dB   -> calibrado a 0 dBFS (comportamiento original)
    //   -12 dB  -> una senal a -12 dBFS recorre la curva entera: satura antes
    //   -18 dB  -> satura todavia antes con la misma senal
    // Los valores positivos dan mas margen (saturan menos). La ganancia previa
    // se deshace a la salida: el control cambia cuanto satura, no el nivel.
    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{ "headroom", 1 },
        "Headroom",
        NormalisableRange<float>(kMinHeadroomDb, kMaxHeadroomDb, 0.1f),
        0.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(v > 0.0f ? "+" : "") + String(v, 1) + " dB"; })));

    layout.add(std::make_unique<AudioParameterChoice>(
        ParameterID{ "oversample", 1 },
        "Oversampling",
        StringArray{ "1x", "2x", "4x", "8x" },
        2));

    return layout;
}

//==============================================================================
ChimirriquiAudioProcessor::ChimirriquiAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
    apvts(*this, nullptr, "PARAMETERS", createParameterLayout())
{
    pMode = apvts.getRawParameterValue("mode");
    pDrive = apvts.getRawParameterValue("drive");
    pCharacter = apvts.getRawParameterValue("character");
    pTone = apvts.getRawParameterValue("tone");
    pLowCut = apvts.getRawParameterValue("lowcut");
    pMix = apvts.getRawParameterValue("mix");
    pOutput = apvts.getRawParameterValue("output");
    pOversample = apvts.getRawParameterValue("oversample");
    pPower = apvts.getRawParameterValue("power");
    pHeadroom = apvts.getRawParameterValue("headroom");

    activeOversamplingIndex.store(pOversample != nullptr ? (int)pOversample->load() : 2);

    apvts.addParameterListener("oversample", this);
}

ChimirriquiAudioProcessor::~ChimirriquiAudioProcessor()
{
    cancelPendingUpdate();
    apvts.removeParameterListener("oversample", this);
}

//==============================================================================
void ChimirriquiAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;

    const auto numChannels = (size_t)juce::jmax(1, juce::jmin(getTotalNumInputChannels(),
        maxProcessedChannels));

    for (int index = 1; index < numOversamplingOptions; ++index)
    {
        auto& os = oversamplers[(size_t)index];

        os = std::make_unique<juce::dsp::Oversampling<float>>(
            numChannels,
            (size_t)index, // 1 -> 2x, 2 -> 4x, 3 -> 8x
            juce::dsp::Oversampling<float>::FilterType::filterHalfBandFIREquiripple,
            true);

        os->setUsingIntegerLatency(true);
        os->initProcessing((size_t)juce::jmax(1, samplesPerBlock));
    }

    // El filtro FIR del sobremuestreo tiene fase lineal y una latencia entera
    // conocida: el dry se retrasa exactamente eso y el mix queda alineado.
    int maxLatency = 0;
    latencyTable.fill(0);

    for (int index = 1; index < numOversamplingOptions; ++index)
        if (const auto& os = oversamplers[(size_t)index])
        {
            latencyTable[(size_t)index] = juce::roundToInt(os->getLatencyInSamples());
            maxLatency = juce::jmax(maxLatency, latencyTable[(size_t)index]);
        }

    dryDelayBufferSize = maxLatency + juce::jmax(1, samplesPerBlock) + 2;
    dryDelayBuffer.setSize((int)numChannels, dryDelayBufferSize, false, false, true);
    dryDelayBuffer.clear();
    dryDelayWritePos = 0;

    dryBuffer.setSize((int)numChannels, juce::jmax(1, samplesPerBlock), false, false, true);

    for (auto& chain : chains)
        chain.prepare(sampleRate);

    // La salida del plugin nunca debe llevar continua: se limpia al final,
    // despues del mix, asi tambien cubre el caso de un dry sin procesar.
    for (auto& dc : outputDc)
    {
        dc.setCutoff(12.0f, sampleRate);
        dc.reset();
    }

    smoothedDriveDb.reset(sampleRate, 0.02);
    smoothedMix.reset(sampleRate, 0.02);
    smoothedOutputDb.reset(sampleRate, 0.02);
    smoothedHeadroomPreDb.reset(sampleRate, 0.02);
    smoothedHeadroomPostDb.reset(sampleRate, 0.02);

    const auto driveDb = pDrive != nullptr ? juce::jlimit(kMinDriveDb, kMaxDriveDb, pDrive->load()) : 0.0f;
    const auto headroomDb = pHeadroom != nullptr ? juce::jlimit(kMinHeadroomDb, kMaxHeadroomDb, pHeadroom->load()) : 0.0f;

    smoothedDriveDb.setCurrentAndTargetValue(driveDb);
    smoothedMix.setCurrentAndTargetValue(pMix != nullptr ? juce::jlimit(0.0f, 100.0f, pMix->load()) * 0.01f : 1.0f);
    smoothedOutputDb.setCurrentAndTargetValue(pOutput != nullptr ? juce::jlimit(kMinOutputDb, kMaxOutputDb, pOutput->load()) : 0.0f);
    smoothedHeadroomPreDb.setCurrentAndTargetValue(headroomDb);
    smoothedHeadroomPostDb.setCurrentAndTargetValue(headroomDb);

    // Medicion estandar ASaudio (RMS ~300 ms + picos): la misma en todos los plugins.
    inputLevels.prepare(sampleRate);
    outputLevels.prepare(sampleRate);

    // La latencia se informa aqui mismo (hilo de mensajes) para que el host la lea justo despues de prepareToPlay.
    setLatencySamples(latencyTable[(size_t)juce::jlimit(0, numOversamplingOptions - 1, activeOversamplingIndex.load())]);
}

void ChimirriquiAudioProcessor::releaseResources()
{
    for (auto& os : oversamplers)
        os.reset();

    dryBuffer.setSize(0, 0);
    dryDelayBuffer.setSize(0, 0);
    // (el retardo del dry se deriva de latencyTable en cada bloque)
    dryDelayWritePos = 0;
    dryDelayBufferSize = 0;
    currentSampleRate = 0.0;
}

bool ChimirriquiAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto mainIn = layouts.getMainInputChannelSet();
    const auto mainOut = layouts.getMainOutputChannelSet();

    if (mainIn != mainOut)
        return false;

    if (mainOut == juce::AudioChannelSet::mono()
        || mainOut == juce::AudioChannelSet::stereo())
        return true;

    return false;
}

//==============================================================================
void ChimirriquiAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto numSamples = buffer.getNumSamples();
    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (int ch = totalNumInputChannels; ch < totalNumOutputChannels; ++ch)
        buffer.clear(ch, 0, numSamples);

    const auto numChannels = juce::jmin(totalNumInputChannels, maxProcessedChannels);

    if (numSamples <= 0 || numChannels <= 0 || dryBuffer.getNumSamples() < numSamples)
        return;

    // ----- parametros del bloque -----
    const auto mode = static_cast<chimirriqui::Mode> (juce::jlimit(0, 4, (int)pMode->load()));
    const auto character = juce::jlimit(-1.0f, 1.0f, pCharacter->load());
    const auto toneDb = juce::jlimit(kMinToneDb, kMaxToneDb, pTone->load());
    const auto lowCutHz = juce::jlimit(kMinLowCutHz, kMaxLowCutHz, pLowCut->load());
    const bool powered = pPower == nullptr || pPower->load() > 0.5f;
    const auto headroomDb = juce::jlimit(kMinHeadroomDb, kMaxHeadroomDb,
        pHeadroom != nullptr ? pHeadroom->load() : 0.0f);

    smoothedDriveDb.setTargetValue(juce::jlimit(kMinDriveDb, kMaxDriveDb, pDrive->load()));
    smoothedMix.setTargetValue(juce::jlimit(0.0f, 100.0f, pMix->load()) * 0.01f);
    smoothedOutputDb.setTargetValue(juce::jlimit(kMinOutputDb, kMaxOutputDb, pOutput->load()));
    smoothedHeadroomPreDb.setTargetValue(headroomDb);
    smoothedHeadroomPostDb.setTargetValue(headroomDb);

    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto& chain = chains[(size_t)ch];
        chain.setMode(mode);
        chain.setCharacter(character);
        chain.setLowCut(lowCutHz);
        chain.setTilt(toneDb);
    }

    // ----- etapa 0: entrada -----
    // El vumetro de entrada mide la senal que entra al plugin, antes del drive
    // y de la saturacion.
    // El dry del MIX es esa misma senal, retrasada por la latencia del
    // sobremuestreo para que el mix sume dos senales alineadas en fase.
    // Medicion estandar ASaudio (ASLevelDetector): la senal tal como llega, antes del drive.
    inputLevels.process(buffer.getArrayOfReadPointers(), numChannels, numSamples);

    // Una sola lectura del indice por bloque: el retardo del dry y el sobremuestreo usan siempre el mismo valor.
    const auto osIndex = juce::jlimit(0, numOversamplingOptions - 1, activeOversamplingIndex.load());
    const int dryDelaySamples = dryDelayBufferSize > 1
        ? juce::jlimit(0, dryDelayBufferSize - 1, latencyTable[(size_t)osIndex])
        : 0;

    const bool dryDelayReady = dryDelayBufferSize > 1
        && dryDelayBuffer.getNumSamples() >= dryDelayBufferSize
        && dryDelayBuffer.getNumChannels() >= numChannels;

    for (int i = 0; i < numSamples; ++i)
    {
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* data = buffer.getWritePointer(ch);
            const auto raw = data[i];

            if (dryDelayReady)
            {
                dryDelayBuffer.setSample(ch, dryDelayWritePos, raw);

                int readPos = dryDelayWritePos - dryDelaySamples;

                if (readPos < 0)
                    readPos += dryDelayBufferSize;

                dryBuffer.setSample(ch, i, dryDelayBuffer.getSample(ch, readPos));
            }
            else
            {
                dryBuffer.setSample(ch, i, raw);
            }
        }

        if (dryDelayReady)
            dryDelayWritePos = (dryDelayWritePos + 1) % dryDelayBufferSize;
    }

    // ----- PWR: bypass limpio -----
    // Apagado = la salida es la entrada retrasada por la latencia (dry), para
    // no cortar el audio ni cambiar la alineacion con el host.
    if (!powered)
    {
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* data = buffer.getWritePointer(ch);
            const auto* dry = dryBuffer.getReadPointer(ch);

            for (int i = 0; i < numSamples; ++i)
                data[i] = dry[i];
        }

        outputLevels.process(buffer.getArrayOfReadPointers(), numChannels, numSamples);
        return;
    }

    // ----- etapa A: drive + headroom + low cut -----
    for (int i = 0; i < numSamples; ++i)
    {
        const auto driveGain = chimirriqui::dbToGain(smoothedDriveDb.getNextValue());
        const auto headroomPre = chimirriqui::dbToGain(-smoothedHeadroomPreDb.getNextValue());

        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* data = buffer.getWritePointer(ch);
            data[i] = chains[(size_t)ch].preShape(data[i] * driveGain * headroomPre);
        }
    }

    // El sesgo de cada modo acompana al drive: el shaper recibe la ganancia
    // total (drive * headroom previo) que acaba de aplicarse en la etapa A.
    {
        const auto shaperGain = chimirriqui::dbToGain(smoothedDriveDb.getCurrentValue()
            - smoothedHeadroomPreDb.getCurrentValue());

        for (int ch = 0; ch < numChannels; ++ch)
            chains[(size_t)ch].setDrive(shaperGain);
    }

    // ----- etapa B: saturacion, con sobremuestreo opcional -----
    // (osIndex ya se leyo al principio del bloque: el retardo del dry y el sobremuestreo usan el mismo valor)

    juce::dsp::AudioBlock<float> fullBlock(buffer);
    auto processedBlock = fullBlock.getSubsetChannelBlock(0, (size_t)numChannels);

    auto* os = (osIndex > 0) ? oversamplers[(size_t)osIndex].get() : nullptr;

    if (os != nullptr)
    {
        const auto effectiveRate = currentSampleRate * (double)os->getOversamplingFactor();
        auto upBlock = os->processSamplesUp(processedBlock);
        const auto upSamples = (int)upBlock.getNumSamples();

        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto& chain = chains[(size_t)ch];
            chain.setInternalRate(effectiveRate);

            auto* data = upBlock.getChannelPointer((size_t)ch);

            for (int i = 0; i < upSamples; ++i)
                data[i] = chain.shape(data[i]);
        }

        os->processSamplesDown(processedBlock);
    }
    else
    {
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto& chain = chains[(size_t)ch];
            chain.setInternalRate(currentSampleRate);

            auto* data = buffer.getWritePointer(ch);

            for (int i = 0; i < numSamples; ++i)
                data[i] = chain.shape(data[i]);
        }
    }

    // ----- etapa C: DC block + tilt, output y mezcla -----
    // La compensacion de nivel SAL <-> OUTPUT se hace desde el editor: con
    // GAIN COMP activo, mover SAL mueve OUTPUT en sentido contrario. El audio
    // thread no aplica gain matching por RMS (evitaba espureos de modulacion).
    for (int i = 0; i < numSamples; ++i)
    {
        const auto mix = smoothedMix.getNextValue();
        const auto outGain = chimirriqui::dbToGain(smoothedOutputDb.getNextValue());
        // Inversa del headroom previo: el wet vuelve a ganancia unidad.
        const auto headroomPost = chimirriqui::dbToGain(smoothedHeadroomPostDb.getNextValue());

        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* wet = buffer.getWritePointer(ch);
            const auto dry = dryBuffer.getReadPointer(ch)[i];

            const auto saturated = chains[(size_t)ch].postShape(wet[i]) * headroomPost;

            // output primero y despues mix contra la entrada
            const auto processed = saturated * outGain;
            const auto mixed = dry + (processed - dry) * mix;

            // DC blocker final: la salida del plugin queda sin continua.
            wet[i] = outputDc[(size_t)ch].process(mixed);
        }
    }

    // ----- niveles para los vumetros -----
    // el vumetro de salida mide la senal final del plugin (despues del mix y del DC blocker)
    outputLevels.process(buffer.getArrayOfReadPointers(), numChannels, numSamples);
}

//==============================================================================
void ChimirriquiAudioProcessor::parameterChanged(const juce::String& parameterID, float newValue)
{
    if (parameterID == "oversample")
        applyOversamplingSelection(juce::jlimit(0, numOversamplingOptions - 1, (int)newValue), true);
}

void ChimirriquiAudioProcessor::applyOversamplingSelection(int index, bool notifyHost) noexcept
{
    index = juce::jlimit(0, numOversamplingOptions - 1, index);
    activeOversamplingIndex.store(index);

    // El retardo del dry lo deriva processBlock del indice activo (latencyTable): aqui no se escribe estado compartido.
    // Este metodo puede llamarse desde cualquier hilo (p. ej. automatizacion del host), y setLatencySamples
    // solo debe llamarse desde el hilo de mensajes: el aviso al host se difiere con AsyncUpdater.
    if (notifyHost)
    {
        pendingLatency.store(latencySamplesForIndex(index), std::memory_order_relaxed);
        triggerAsyncUpdate();
    }
}

void ChimirriquiAudioProcessor::handleAsyncUpdate()
{
    // Hilo de mensajes: aqui si se puede avisar al host del cambio de latencia.
    setLatencySamples(pendingLatency.load(std::memory_order_relaxed));
}

int ChimirriquiAudioProcessor::latencySamplesForIndex(int index) const noexcept
{
    if (index <= 0 || index >= numOversamplingOptions)
        return 0;

    return latencyTable[(size_t)index];
}

//==============================================================================
juce::AudioProcessorEditor* ChimirriquiAudioProcessor::createEditor()
{
    return new ChimirriquiAudioProcessorEditor(*this);
}

bool ChimirriquiAudioProcessor::hasEditor() const { return true; }

//==============================================================================
const juce::String ChimirriquiAudioProcessor::getName() const { return JucePlugin_Name; }
bool ChimirriquiAudioProcessor::acceptsMidi() const { return false; }
bool ChimirriquiAudioProcessor::producesMidi() const { return false; }
bool ChimirriquiAudioProcessor::isMidiEffect() const { return false; }
double ChimirriquiAudioProcessor::getTailLengthSeconds() const { return 0.0; }

int ChimirriquiAudioProcessor::getNumPrograms() { return 1; }
int ChimirriquiAudioProcessor::getCurrentProgram() { return 0; }
void ChimirriquiAudioProcessor::setCurrentProgram(int) {}
const juce::String ChimirriquiAudioProcessor::getProgramName(int) { return "Default"; }
void ChimirriquiAudioProcessor::changeProgramName(int, const juce::String&) {}

//==============================================================================
juce::ValueTree ChimirriquiAudioProcessor::getUiState()
{
    return apvts.state.getOrCreateChildWithName("UI", nullptr);
}

//==============================================================================
void ChimirriquiAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void ChimirriquiAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        if (xml->hasTagName(apvts.state.getType()))
        {
            apvts.replaceState(juce::ValueTree::fromXml(*xml));

            if (pOversample != nullptr)
                applyOversamplingSelection((int)pOversample->load(), true);
        }
    }
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ChimirriquiAudioProcessor();
}