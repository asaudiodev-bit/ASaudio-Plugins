#pragma once
#include <JuceHeader.h>
#include "BusCompEngine.h"

class BusCompAudioProcessor : public juce::AudioProcessor,
                              private juce::AsyncUpdater
{
public:
    BusCompAudioProcessor();
    ~BusCompAudioProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Pegote"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    // Ajustes de UI que NO son parametros (tema, zoom, estilo de la curva, burbujas, modo de medidor).
    // Viven como hijo "UI" del estado del plugin.
    juce::ValueTree getUiState() { return apvts.state.getOrCreateChildWithName ("UI", nullptr); }

    // ---- Medicion publicada sin bloqueos (hilo de audio -> editor) ----
    // Niveles por canal (0 = L, 1 = R) de un bus (entrada o salida), en dBFS. Medicion estandar ASaudio (ASLevelDetector).
    using ChannelLevels = asaudio::ASLevels;

    // Lo acumulado desde la ultima llamada. Lo llama SOLO el editor (hilo de mensajes).
    struct MeterSnapshot
    {
        ChannelLevels in, out;      // entrada y salida (la salida incluye makeup y color)
        float grDb = 0.0f;          // maxima reduccion de ganancia (>= 0), dB
    };
    MeterSnapshot takeMeterSnapshot() noexcept;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    void handleAsyncUpdate() override;                  // setLatencySamples fuera del hilo de audio
    void applyOversampling (int stages) noexcept;       // cambia el factor del motor (2^stages); hilo de audio o prepareToPlay

    // Medicion estandar ASaudio (RMS ~300 ms + picos), igual en todos los plugins: ver ASLevelDetector.h
    asaudio::ASLevelDetector inLevels, outLevels;

    buscomp::Compressor comp;

    // ---- oversampling del motor (Off, x2, x4, x8) ----
    // FIR de fase lineal con latencia entera. El dry del Mix se retrasa lo mismo que el oversampling (anillo de abajo)
    // para que la mezcla paralela no tenga filtro peine, y la latencia se informa al host.
    static constexpr int kRingSize = 4096;              // potencia de 2; tope de la latencia del oversampling
    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 3> oversamplers;   // x2, x4, x8
    std::array<int, 4> latencyForStages { 0, 0, 0, 0 }; // latencia (muestras) segun las etapas 0..3
    int activeStages = 0, maxBlock = 512, ringPos = 0, dryDelay = 0;
    double baseSampleRate = 48000.0;
    std::vector<float> dryRing[2], dryOut[2];           // dry retrasado (compensa la latencia del oversampling)
    std::atomic<int> pendingLatency { 0 };

    std::atomic<float> grPeak { 0.0f };

    std::atomic<float>* pCompIn = nullptr;
    std::atomic<float>* pThreshold = nullptr;
    std::atomic<float>* pRatio = nullptr;
    std::atomic<float>* pAttack = nullptr;
    std::atomic<float>* pRelease = nullptr;
    std::atomic<float>* pMakeup = nullptr;
    std::atomic<float>* pMix = nullptr;
    std::atomic<float>* pKnee = nullptr;
    std::atomic<float>* pScHpf = nullptr;
    std::atomic<float>* pOversampling = nullptr;
    juce::SmoothedValue<float> mixSmoothed;     // Mix 0..1, suavizado 20 ms

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BusCompAudioProcessor)
};

