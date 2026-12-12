#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // Si el texto escrito no tiene numero, se devuelve 'fallback' (evita NaN en el parametro)
    float numOr (const juce::String& s, float fallback)
    {
        const double n = asaudio::text::parseNumber (s);
        return std::isnan (n) ? fallback : (float) n;
    }
}

BusCompAudioProcessor::BusCompAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createLayout())
{
    pCompIn       = apvts.getRawParameterValue ("compIn");
    pThreshold    = apvts.getRawParameterValue ("threshold");
    pRatio        = apvts.getRawParameterValue ("ratio");
    pAttack       = apvts.getRawParameterValue ("attack");
    pRelease      = apvts.getRawParameterValue ("release");
    pMakeup       = apvts.getRawParameterValue ("makeup");
    pMix          = apvts.getRawParameterValue ("mix");
    pKnee         = apvts.getRawParameterValue ("knee");
    pScHpf        = apvts.getRawParameterValue ("scHpf");
    pOversampling = apvts.getRawParameterValue ("oversampling");
}

juce::AudioProcessorValueTreeState::ParameterLayout BusCompAudioProcessor::createLayout()
{
    using Attr = juce::AudioParameterFloatAttributes;
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "compIn", 1 }, "PWR", true));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "threshold", 1 }, "Threshold",
        juce::NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -24.0f,      // dBFS reales; -24 = punto de referencia (3 dB de GR con -18 dBFS en 2:1)
        Attr().withStringFromValueFunction ([] (float v, int) { return asaudio::text::db (v, 1); })
              .withValueFromStringFunction ([] (const juce::String& s) { return numOr (s, -24.0f); })));

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "ratio", 1 }, "Ratio",
        juce::StringArray { "2:1", "4:1", "10:1" }, 0));

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "attack", 1 }, "Attack (ms)",
        juce::StringArray { ".1", ".3", "1", "3", "10", "30" }, 5));

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "release", 1 }, "Release (s)",
        juce::StringArray { ".1", ".3", ".6", "1.2", "AUTO" }, 0));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "makeup", 1 }, "Output",
        juce::NormalisableRange<float> (0.0f, 24.0f, 0.1f), 0.0f,
        Attr().withStringFromValueFunction ([] (float v, int) { return asaudio::text::db (v, 1); })
              .withValueFromStringFunction ([] (const juce::String& s) { return numOr (s, 0.0f); })));

    // mezcla dry/wet (parallel compression): 0..100 %, por defecto 100 % (todo comprimido)
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "mix", 1 }, "Mix",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f,
        Attr().withStringFromValueFunction ([] (float v, int) { return asaudio::text::percent (v); })
              .withValueFromStringFunction ([] (const juce::String& s) { return numOr (s, 100.0f); })));

    // knee: ancho del codo en dB (0..24; 0 = knee duro), mostrado con su valor real en dB. Por defecto 14.3 dB.
    // Su control vive debajo de la curva.
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "knee", 1 }, "Knee",
        juce::NormalisableRange<float> (0.0f, 24.0f, 0.1f), 14.3f,
        Attr().withStringFromValueFunction ([] (float v, int) { return juce::String (v, 1) + " dB"; })
              .withValueFromStringFunction ([] (const juce::String& s) { return juce::jlimit (0.0f, 24.0f, numOr (s, 14.3f)); })));

    // SC-HPF: pasa alto (12 dB/oct) solo sobre la senal que entra al detector. 0 = OFF; despues 20..500 Hz en escala logaritmica.
    // El primer tramo del recorrido del knob es OFF; el resto es 20..500 Hz (el salto OFF -> 20 Hz es intencional).
    {
        static constexpr float kOffZone = 0.04f;
        juce::NormalisableRange<float> scRange (
            0.0f, 500.0f,
            [] (float, float, float p) { return p < kOffZone ? 0.0f : 20.0f * std::pow (25.0f, (p - kOffZone) / (1.0f - kOffZone)); },
            [] (float, float, float v) { return v < 20.0f ? 0.0f : kOffZone + (1.0f - kOffZone) * std::log (v / 20.0f) / std::log (25.0f); },
            [] (float, float, float v) { return v < 10.0f ? 0.0f : juce::jlimit (20.0f, 500.0f, std::round (v)); });

        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { "scHpf", 1 }, "SC-HPF", scRange, 0.0f,
            Attr().withStringFromValueFunction ([] (float v, int) { return v < 1.0f ? juce::String ("OFF") : asaudio::text::hz (v); })
                  .withValueFromStringFunction ([] (const juce::String& s)
                  {
                      if (s.trim().startsWithIgnoreCase ("off")) return 0.0f;
                      float n = numOr (s, 0.0f);
                      if (s.containsIgnoreCase ("k")) n *= 1000.0f;
                      return n < 10.0f ? 0.0f : juce::jlimit (20.0f, 500.0f, n);
                  })));
    }

    // Oversampling del motor (se elige en ajustes): Off, x2, x4, x8. Por defecto x2. Cambiarlo cambia la latencia.
    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "oversampling", 1 }, "Oversampling",
        juce::StringArray { "Off", "x2", "x4", "x8" }, 1));

    return layout;
}

void BusCompAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    baseSampleRate = sampleRate;
    maxBlock = juce::jmax (1, samplesPerBlock);

    // un oversampler por factor (x2, x4, x8): FIR de fase lineal y latencia entera
    using OS = juce::dsp::Oversampling<float>;
    for (size_t i = 0; i < oversamplers.size(); ++i)
    {
        oversamplers[i] = std::make_unique<OS> (2, i + 1, OS::filterHalfBandFIREquiripple, true, true);
        oversamplers[i]->initProcessing ((size_t) maxBlock);
        latencyForStages[i + 1] = juce::jmin (kRingSize - 1, juce::roundToInt (oversamplers[i]->getLatencyInSamples()));
    }
    for (auto& v : dryRing) v.assign ((size_t) kRingSize, 0.0f);
    for (auto& v : dryOut)  v.assign ((size_t) maxBlock, 0.0f);
    ringPos = 0;

    applyOversampling (juce::jlimit (0, 3, (int) pOversampling->load()));     // prepara el motor a fs * 2^etapas
    setLatencySamples (dryDelay);

    mixSmoothed.reset (sampleRate, 0.02);                          // 20 ms: sin zipper al mover Mix
    mixSmoothed.setCurrentAndTargetValue (pMix->load() * 0.01f);
    inLevels.prepare (sampleRate);
    outLevels.prepare (sampleRate);
    grPeak.store (0.0f);
}

void BusCompAudioProcessor::applyOversampling (int stages) noexcept
{
    activeStages = stages;
    comp.prepare (baseSampleRate * (double) (1 << stages));        // constantes de tiempo y filtros a la frecuencia interna
    if (stages > 0 && oversamplers[(size_t) stages - 1] != nullptr)
        oversamplers[(size_t) stages - 1]->reset();

    dryDelay = latencyForStages[(size_t) stages];
    for (auto& v : dryRing) std::fill (v.begin(), v.end(), 0.0f);
    ringPos = 0;

    pendingLatency.store (dryDelay);
    triggerAsyncUpdate();                                          // informar la latencia al host desde el hilo de mensajes
}

void BusCompAudioProcessor::handleAsyncUpdate()
{
    setLatencySamples (pendingLatency.load());
}

bool BusCompAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainInputChannelSet() == layouts.getMainOutputChannelSet();
}

void BusCompAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int total = buffer.getNumSamples();
    if (buffer.getNumChannels() < 2 || total == 0)
        return;

    // medidor de entrada: la senal tal como llega (antes de tocarla)
    inLevels.process (buffer.getArrayOfReadPointers(), buffer.getNumChannels(), total);

    // cambio de oversampling (Off / x2 / x4 / x8): re-prepara el motor a la nueva frecuencia interna
    const int wantedStages = juce::jlimit (0, 3, (int) pOversampling->load());
    if (wantedStages != activeStages)
        applyOversampling (wantedStages);

    comp.setParameters (pThreshold->load(),
                        (int) pRatio->load(),
                        (int) pAttack->load(),
                        (int) pRelease->load(),
                        pMakeup->load(),
                        pCompIn->load() > 0.5f,
                        true,                                    // color: siempre activo (sin control en la interfaz)
                        pKnee->load(),
                        pScHpf->load());

    float* l = buffer.getWritePointer (0);
    float* r = buffer.getWritePointer (1);

    mixSmoothed.setTargetValue (pMix->load() * 0.01f);
    float maxGr = 0.0f;

    juce::dsp::AudioBlock<float> block (buffer);
    auto stereo = block.getSubsetChannelBlock (0, 2);
    constexpr int ringMask = kRingSize - 1;

    // se procesa en trozos de a lo sumo maxBlock muestras (el oversampler y el buffer del dry estan dimensionados para eso)
    for (int start = 0; start < total; start += maxBlock)
    {
        const int n = juce::jmin (maxBlock, total - start);
        float* cl = l + start;
        float* cr = r + start;
        float* dL = dryOut[0].data();
        float* dR = dryOut[1].data();

        // 1) entrada: dry retrasado (misma latencia que el oversampling)
        for (int i = 0; i < n; ++i)
        {
            const float inL = cl[i], inR = cr[i];

            dryRing[0][(size_t) ringPos] = inL;
            dryRing[1][(size_t) ringPos] = inR;
            const int rp = (ringPos - dryDelay) & ringMask;
            dL[i] = dryRing[0][(size_t) rp];
            dR[i] = dryRing[1][(size_t) rp];
            ringPos = (ringPos + 1) & ringMask;
        }

        // 2) motor: directo (Off) o a fs * 2^etapas entre el upsampling y el downsampling
        if (activeStages == 0)
        {
            for (int i = 0; i < n; ++i)
                maxGr = juce::jmax (maxGr, comp.processFrame (cl[i], cr[i]));
        }
        else
        {
            auto chunk = stereo.getSubBlock ((size_t) start, (size_t) n);
            auto& os = *oversamplers[(size_t) activeStages - 1];
            auto up = os.processSamplesUp (chunk);
            float* ul = up.getChannelPointer (0);
            float* ur = up.getChannelPointer (1);
            const int un = (int) up.getNumSamples();

            for (int j = 0; j < un; ++j)
                maxGr = juce::jmax (maxGr, comp.processFrame (ul[j], ur[j]));

            os.processSamplesDown (chunk);
        }

        // 3) mezcla dry/wet: cl, cr ahora son la senal comprimida (wet); dL, dR la original (dry) con la misma latencia
        for (int i = 0; i < n; ++i)
        {
            const float mx = mixSmoothed.getNextValue();
            cl[i] = dL[i] + mx * (cl[i] - dL[i]);
            cr[i] = dR[i] + mx * (cr[i] - dR[i]);
        }
    }

    // medidor de salida (incluye makeup y mezcla) y reduccion de ganancia
    outLevels.process (buffer.getArrayOfReadPointers(), buffer.getNumChannels(), total);
    grPeak.store (juce::jmax (grPeak.load (std::memory_order_relaxed), maxGr), std::memory_order_relaxed);
}

BusCompAudioProcessor::MeterSnapshot BusCompAudioProcessor::takeMeterSnapshot() noexcept
{
    MeterSnapshot s;
    s.in  = inLevels.read();
    s.out = outLevels.read();
    s.grDb = grPeak.exchange (0.0f);
    return s;
}

juce::AudioProcessorEditor* BusCompAudioProcessor::createEditor()
{
    return new BusCompAudioProcessorEditor (*this);
}

void BusCompAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void BusCompAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BusCompAudioProcessor();
}
