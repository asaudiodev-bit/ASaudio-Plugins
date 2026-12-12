#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include "DSP/SaturationChain.h"

#include <ASaudioUI/Meters/ASLevelDetector.h>

#include <array>
#include <atomic>
#include <memory>

//==============================================================================
/**
    Chimirriqui: saturacion multietapa con cinco caracteres propios.

    Este procesador no contiene codigo de terceros: el diseno de las curvas y
    de la cadena es original y esta documentado en Source/DSP/.
*/
class ChimirriquiAudioProcessor final : public juce::AudioProcessor,
                                     private juce::AudioProcessorValueTreeState::Listener,
                                     private juce::AsyncUpdater
{
public:
    //==============================================================================
    ChimirriquiAudioProcessor();
    ~ChimirriquiAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    //==============================================================================
    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    //==============================================================================
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    //==============================================================================
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    /** Estado de la interfaz (tema, zoom, burbujas, ...). Se guarda dentro del estado del plugin. */
    juce::ValueTree getUiState();

    juce::AudioProcessorValueTreeState apvts;

    //==============================================================================
    /** Niveles de los vumetros (dBFS) con la medicion estandar de ASaudioUI (RMS ~300 ms + picos, igual en todos
        los plugins). El de entrada se toma a la entrada del plugin (antes del drive); el de salida es la senal
        final del plugin (despues del mix). El editor llama a read() desde su Timer. */
    asaudio::ASLevelDetector inputLevels, outputLevels;

private:
    static int channelIndex (int channel) noexcept { return juce::jlimit (0, maxProcessedChannels - 1, channel); }

    //==============================================================================
    //==============================================================================
    static constexpr int maxProcessedChannels = 2;
    static constexpr int numOversamplingOptions = 4; // 1x, 2x, 4x, 8x

    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void handleAsyncUpdate() override;   // informa la latencia al host desde el hilo de mensajes

    void applyOversamplingSelection (int index, bool notifyHost) noexcept;
    int  latencySamplesForIndex (int index) const noexcept;

    //==============================================================================
    std::array<chimirriqui::SaturationChain, maxProcessedChannels> chains;

    /** DC blocker final, despues del mix: limpia la continua que pueda venir
        del shaper o del propio material, sin tocar la banda audible. */
    std::array<chimirriqui::DcBlocker2, maxProcessedChannels> outputDc;

    /** Indice 0 = sin sobremuestreo; 1..3 = 2x, 4x, 8x. */
    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, numOversamplingOptions> oversamplers;

    std::atomic<int> activeOversamplingIndex { 2 }; // 4x por defecto

    juce::AudioBuffer<float> dryBuffer;

    /** Retardo del dry para alinearlo con la latencia del sobremuestreo.
        Sin esto, el mix sumaba dos senales desfasadas y generaba filtros peine. */
    juce::AudioBuffer<float> dryDelayBuffer;
    /** Latencia (muestras) de cada opcion de sobremuestreo; se calcula en prepareToPlay.
        El hilo de audio deriva de aqui el retardo del dry segun el indice activo: no hay estado compartido que escribir. */
    std::array<int, numOversamplingOptions> latencyTable {};
    std::atomic<int> pendingLatency { 0 };   // latencia a informar al host (la aplica handleAsyncUpdate)
    int dryDelayWritePos = 0;
    int dryDelayBufferSize = 0;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedDriveDb;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedMix;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedOutputDb;
    // Headroom: se aplica como ganancia previa al shaper y su inversa despues,
    // con dos rampas identicas para que el wet quede a unidad.
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedHeadroomPreDb;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedHeadroomPostDb;
    double currentSampleRate = 0.0;

    //==============================================================================
    std::atomic<float>* pMode          = nullptr;
    std::atomic<float>* pDrive         = nullptr;
    std::atomic<float>* pCharacter     = nullptr;
    std::atomic<float>* pTone          = nullptr;
    std::atomic<float>* pLowCut        = nullptr;
    std::atomic<float>* pMix           = nullptr;
    std::atomic<float>* pOutput        = nullptr;
    std::atomic<float>* pOversample    = nullptr;
    std::atomic<float>* pPower         = nullptr;
    std::atomic<float>* pHeadroom      = nullptr;

    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChimirriquiAudioProcessor)
};
