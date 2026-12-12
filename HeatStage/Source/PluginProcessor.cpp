#include "PluginProcessor.h"
#include "PluginEditor.h"

SatProcessor::SatProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
    apvts(*this, nullptr, "STATE", createLayout())
{
    pVoicing = apvts.getRawParameterValue("voicing"); pSpeed = apvts.getRawParameterValue("speed");
    pInput = apvts.getRawParameterValue("input");
    pOutput = apvts.getRawParameterValue("output");   pMix = apvts.getRawParameterValue("mix");
    pTone = apvts.getRawParameterValue("tone"); pBias = apvts.getRawParameterValue("bias");
    pHeadroom = apvts.getRawParameterValue("headroom");
    pOversampling = apvts.getRawParameterValue("oversampling");
    pPower = apvts.getRawParameterValue("power");
}

juce::AudioProcessorValueTreeState::ParameterLayout SatProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    // Texto del parametro = texto que muestra el knob (el SliderAttachment usa getText).
    auto dbText = [](float v, int len)
    {
        const String s = (v > 0.0f ? String("+") : String()) + String(v, 1) + " dB";
        return len > 0 ? s.substring(0, len) : s;
    };
    auto signedPctText = [](float v, int len)
    {
        const String s = (v > 0.0f ? String("+") : String()) + String(v, 0) + " %";
        return len > 0 ? s.substring(0, len) : s;
    };
    auto pctText = [](float v, int len)
    {
        const String s = String(v, 0) + " %";
        return len > 0 ? s.substring(0, len) : s;
    };

    StringArray names;
    for (int i = 0; i < sat::catalog::numVoicings; ++i)
        names.add(String(sat::catalog::types[sat::catalog::voicings[i].type].name) + " - " + sat::catalog::voicings[i].name);

    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ "voicing", 1 }, "Mode", names, 0));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ "speed", 1 }, "Tape Speed",
        StringArray{ sat::catalog::speedNames[0], sat::catalog::speedNames[1], sat::catalog::speedNames[2] }, 1));
    // Input: -12..+36 (0 dB queda a ~10 h del recorrido). Output: espejado, -36..+12 (0 dB a ~2 h).
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ "input", 1 }, "Input", NormalisableRange<float>(-12.0f, 36.0f, 0.1f), 0.0f,
        AudioParameterFloatAttributes().withLabel("dB").withStringFromValueFunction(dbText)));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ "output", 1 }, "Output Trim", NormalisableRange<float>(-36.0f, 12.0f, 0.1f), 0.0f,
        AudioParameterFloatAttributes().withLabel("dB").withStringFromValueFunction(dbText)));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ "mix", 1 }, "Mix", NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f,
        AudioParameterFloatAttributes().withLabel("%").withStringFromValueFunction(pctText)));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ "link", 1 }, "Link Input/Output", true));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ "tone", 1 }, "Tone", NormalisableRange<float>(-6.0f, 6.0f, 0.1f), 0.0f,
        AudioParameterFloatAttributes().withLabel("dB").withStringFromValueFunction(dbText)));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ "bias", 1 }, "Bias", NormalisableRange<float>(-100.0f, 100.0f, 1.0f), 0.0f,
        AudioParameterFloatAttributes().withLabel("%").withStringFromValueFunction(signedPctText)));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ "headroom", 1 }, "Headroom", NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        AudioParameterFloatAttributes().withLabel("dB").withStringFromValueFunction(dbText)));
    // PWR: switch arriba = plugin encendido. El parametro se llama "power" y el bypass
    // del motor se activa cuando power esta apagado.
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ "power", 1 }, "Power", true));
    // Oversampling del motor (se elige en ajustes): Off, x2, x4, x8. Por defecto x2.
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ "oversampling", 1 }, "Oversampling",
        StringArray{ "Off", "x2", "x4", "x8" }, 1));
    return layout;
}

bool SatProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo()) && out == layouts.getMainInputChannelSet();
}

void SatProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    lastStages = juce::jlimit(0, 3, (int)pOversampling->load());
    engine.setOversamplingStages(lastStages);
    engine.prepare(sampleRate, samplesPerBlock, getTotalNumOutputChannels());
    latency = engine.getLatencySamples();
    lastLatency = latency;
    setLatencySamples(latency);

    // Linea de retardo del bypass: se dimensiona para la latencia maxima posible
    // (8x) + el bloque mas grande que pueda pedir el host.
    bypassDelaySize = 8192 + juce::jmax(1, samplesPerBlock);
    bypassDelay.setSize(juce::jmax(1, getTotalNumOutputChannels()), bypassDelaySize, false, false, true);
    bypassDelay.clear();
    bypassWritePos = 0;
}

void SatProcessor::handleAsyncUpdate()
{
    setLatencySamples(pendingLatency.load());
}

void SatProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int nSamples = buffer.getNumSamples();
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch) buffer.clear(ch, 0, nSamples);

    // La linea de retardo se mantiene al dia SIEMPRE (tambien con el plugin encendido):
    // asi al apagar PWR ya hay historia valida y el bypass sale alineado.
    if (bypassDelaySize > 0 && bypassDelay.getNumChannels() > 0 && nSamples > 0)
    {
        const int numCh = juce::jmin(getTotalNumInputChannels(), bypassDelay.getNumChannels());
        int remaining = nSamples, src = 0;

        while (remaining > 0)
        {
            const int chunk = juce::jmin(remaining, bypassDelaySize - bypassWritePos);
            for (int ch = 0; ch < numCh; ++ch)
                bypassDelay.copyFrom(ch, bypassWritePos, buffer, ch, src, chunk);
            bypassWritePos = (bypassWritePos + chunk) % bypassDelaySize;
            src += chunk; remaining -= chunk;
        }
    }

    // PWR apagado: TRUE BYPASS - la senal seca pasa sin procesar y sin las ganancias
    // de Input/Output. Se retrasa la latencia del motor para que el host siga compensando.
    if (pPower != nullptr && pPower->load() < 0.5f)
    {
        // El bloque actual YA se escribio en la linea de retardo, asi que el writePos apunta
        // al final del bloque: la muestra i del bloque esta en (writePos - n + i).
        // Con retardo D hay que empezar a leer en (writePos - n - D).
        int delay = engine.getLatencySamples();
        delay = juce::jlimit(0, juce::jmax(0, bypassDelaySize - nSamples - 1), delay);

        if (delay > 0 && bypassDelay.getNumChannels() > 0 && nSamples > 0 && nSamples < bypassDelaySize)
        {
            const int numCh = juce::jmin(getTotalNumInputChannels(), bypassDelay.getNumChannels());
            int readPos = bypassWritePos - nSamples - delay;
            while (readPos < 0) readPos += bypassDelaySize;
            readPos %= bypassDelaySize;

            int remaining = nSamples, dst = 0;

            while (remaining > 0)
            {
                const int chunk = juce::jmin(remaining, bypassDelaySize - readPos);
                for (int ch = 0; ch < numCh; ++ch)
                    buffer.copyFrom(ch, dst, bypassDelay, ch, readPos, chunk);
                readPos = (readPos + chunk) % bypassDelaySize;
                dst += chunk; remaining -= chunk;
            }
        }

        for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
            buffer.clear(ch, 0, nSamples);

        engine.reportBypassLevels(buffer);   // los vumetros siguen mostrando la senal que pasa
        return;
    }

    // Oversampling elegido en los ajustes: el motor lo aplica en el proximo bloque.
    const int wantStages = juce::jlimit(0, 3, (int)pOversampling->load());
    if (wantStages != lastStages) { lastStages = wantStages; engine.setOversamplingStages(wantStages); }

    SatEngine::Settings st;
    st.voicing = (int)pVoicing->load(); st.speed = (int)pSpeed->load(); st.drive = 0.5f;   // Drive fijo en 5
    st.toneDb = pTone->load(); st.bias = pBias->load() / 100.0f;
    st.inputDb = pInput->load(); st.mix = pMix->load() / 100.0f;
    st.outputDb = pOutput->load(); st.headroomDb = pHeadroom->load();
    st.sensDb = sensDb.load();
    engine.process(buffer, st);

    // la latencia cambia con el factor de sobremuestreo: se informa al host desde el hilo de mensajes
    const int lat = engine.getLatencySamples();
    if (lat != lastLatency) { lastLatency = lat; pendingLatency.store(lat); triggerAsyncUpdate(); }
}

juce::AudioProcessorEditor* SatProcessor::createEditor() { return new SatEditor(*this); }

void SatProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary(*xml, destData);
}

void SatProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(apvts.state.getType()))
        {
            apvts.replaceState(juce::ValueTree::fromXml(*xml));
            // La sensibilidad es un ajuste interno (no un parametro): se restaura desde "UI" aunque no
            // haya editor abierto.
            const auto ui = getUiState();
            sensDb.store(juce::jlimit(-18.0f, 0.0f, (float)(double)ui.getProperty("sensDb", SatEngine::kDefaultSensDb)));
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SatProcessor(); }