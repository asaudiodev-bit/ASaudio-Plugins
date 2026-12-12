#pragma once
#include <JuceHeader.h>
#include "DSP/SatEngine.h"

#define SAT_PLUGIN_TITLE "HeatStage"

class SatProcessor : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    SatProcessor();
    ~SatProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    SatEngine& getEngine() noexcept { return engine; }
    // Sensibilidad de entrada del motor (ajuste interno, no es un parametro APVTS). Se guarda en "UI".
    void setSensitivityDb (float db) noexcept { sensDb.store (juce::jlimit (-18.0f, 0.0f, db)); }
    float getSensitivityDb() const noexcept { return sensDb.load(); }
    juce::AudioProcessorValueTreeState apvts;
    // Ajustes de interfaz que no son parametros (tema, estilo de la curva): viven en el estado del plugin.
    juce::ValueTree getUiState() { return apvts.state.getOrCreateChildWithName("UI", nullptr); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void handleAsyncUpdate() override;            // informa al host la latencia nueva (hilo de mensajes)

    std::atomic<float>* pVoicing = nullptr; std::atomic<float>* pSpeed = nullptr;
    std::atomic<float>* pInput = nullptr; std::atomic<float>* pOutput = nullptr; std::atomic<float>* pMix = nullptr;
    std::atomic<float>* pTone = nullptr; std::atomic<float>* pBias = nullptr;
    std::atomic<float>* pHeadroom = nullptr; std::atomic<float>* pOversampling = nullptr;
    std::atomic<float>* pPower = nullptr;

    SatEngine engine;
    std::atomic<float> sensDb { SatEngine::kDefaultSensDb };
    int latency = 0;
    int lastStages = -1, lastLatency = -1;
    std::atomic<int> pendingLatency { 0 };
    // Bypass (PWR apagado): la senal seca se retrasa la misma latencia que el motor
    // para que el host siga compensando y no se desalinee al apagar/encender.
    juce::AudioBuffer<float> bypassDelay;
    int bypassDelaySize = 0, bypassWritePos = 0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SatProcessor)
};