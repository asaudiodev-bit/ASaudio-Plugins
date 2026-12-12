#pragma once

#include "Communication/GlobalParameterManager.h"
#include "DSP/SummingDSP.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <ASaudioUI/Meters/ASLevelDetector.h>

#include <array>
#include <atomic>

class SummingAudioProcessor final : public juce::AudioProcessor,
    public juce::AudioProcessorValueTreeState::Listener,
    public summing::GlobalParameterManager::Listener,
    private juce::Timer
{
public:
    SummingAudioProcessor();
    ~SummingAudioProcessor() override;

    //==============================================================================
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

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

    //==============================================================================
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void globalParameterChanged(summing::GlobalParamId parameter, float value) override;
    void activeBusesChanged(std::uint32_t mask) override;

    //==============================================================================
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    juce::AudioProcessorValueTreeState apvts;

    summing::BusId getCurrentBus() const noexcept { return currentBus.load(std::memory_order_relaxed); }
    summing::BusId getBusId() const noexcept { return getCurrentBus(); }
    juce::String getCurrentBusName() const;
    int getModeIndex() const noexcept { return modeIndex.load(std::memory_order_relaxed); }
    bool isAnalysisLoaded() const noexcept { return analysisLoaded.load(std::memory_order_relaxed); }

    /** Niveles de los vumetros (dBFS) con la medicion estandar de ASaudioUI (RMS ~300 ms + picos, igual en todos los
        plugins). Entrada: post-INPUT gain, pre-DSP. Salida: post-cadena DSP y post-OUTPUT gain.
        El editor llama a read() desde su Timer. */
    asaudio::ASLevelDetector inputLevels, outputLevels;

    /** Descarta lo acumulado desde la ultima lectura (picos y RMS del intervalo). Se usa al abrir el editor y mientras
        el PWR esta apagado, para no mostrar un maximo viejo al volver. */
    void resetVuPeakLatches() noexcept
    {
        (void) inputLevels.read();
        (void) outputLevels.read();
    }

    /** Llamado desde la GUI en el hilo de mensajes. */
    void requestBusChange(int newModeIndex);

    /** Factor de oversampling de la region no lineal: 0 = Off, 1 = 2x, 2 = 4x, 3 = 8x.

        Reconstruye el oversampler de las cinco cadenas (reserva memoria) y
        reajusta la latencia reportada al host. Llamar SOLO desde el hilo de
        mensajes. Mientras dura el cambio el hilo de audio usa try-lock: si llega
        un bloque, sale seco (~10 ms). */
    void setOversamplingMode(int newOversamplingIdx);

    /** Igual que setOversamplingMode(), y ademas comparte el ajuste con el resto
        de instancias (GlobalParameterManager). Llamar desde el hilo de mensajes
        (GUI, cambio de estado). */
    void setOversamplingModeShared(int newOversamplingIdx);

    /** Cambia el modo de medidor (0 = RMS, 1 = PEAK, 2 = RMS+PEAK) y lo comparte
        con el resto de instancias. Llamar desde el hilo de mensajes. */
    void setMeterModeShared(int newMeterMode);

    /** Cambia el tema (0 = DEFAULT, 1 = BLACK) y lo comparte con el resto de
        instancias. Llamar desde el hilo de mensajes. */
    void setThemeShared(int newThemeIndex);

    /** Enciende o apaga el piso de ruido SOLO en esta instancia (no avisa a las
        demas; para eso esta setNoiseFloorEnabledShared()). Se aplica a las cinco
        cadenas, pero Mix Bus no suma ruido aunque este encendido: ese es el rol
        del bus (ver SummingDSP::isNoiseFloorActive()).

        Solo escribe un atomic en cada cadena: no reserva memoria ni toca el
        estado DSP, asi que no hace falta suspender el procesado. */
    void setNoiseFloorEnabled(bool shouldEnable);

    /** Igual que setNoiseFloorEnabled(), y ademas comparte el ajuste con el resto
        de instancias (GlobalParameterManager): apagarlo en cualquier bus o en el
        Mix lo apaga en todas, y lo mismo al encenderlo. Llamar desde el hilo de
        mensajes (checkbox de Settings). */
    void setNoiseFloorEnabledShared(bool shouldEnable);

    //==============================================================================
    // Estado de UI (persistente en el estado del plugin, no en el APVTS).
    // Lo escribe el editor y lo serializa getStateInformation.
    float lastWindowScale{ 1.0f };  // valores permitidos: 0.75 / 1.0 / 1.25 / 1.5
    int lastScopeStyle{ 0 };
    int lastThemeIdx{ 0 };
    int lastOversamplingIdx{ 2 }; // 4x por defecto (indice 2)

    /** GAIN COMP (solo Mix Bus): compensa INPUT en el DSP. La ganancia de salida
        efectiva es OUTPUT(param) - INPUT (si INPUT = -3 dB, la salida sube +3 dB).
        El editor muestra ese valor efectivo en el knob OUTPUT (OutputGainBinding):
        el parametro guarda el ajuste manual de OUTPUT, independiente de INPUT.
        Se calcula en readParametersForBlock(), asi que funciona con la GUI
        cerrada, con automatizacion del host y al cargar presets.
        Atomico: lo escribe la GUI y lo lee el hilo de audio. */
    std::atomic<bool> gainCompensation{ true };

    /** Modo de los medidores LED:
          0 = RMS, 1 = PEAK (pico del bloque, por defecto), 2 = RMS + pico. */
    int meterMode{ 1 };

    /** Piso de ruido (checkbox "Noise floor" de Settings), ENCENDIDO por defecto.
        Compartido entre instancias (GlobalParamId::noiseFloor). Se persiste en
        UI_STATE (clave "noiseFloorOn") y se aplica a las cinco cadenas. */
    bool noiseFloorEnabled{ true };

private:
    void timerCallback() override;
    void registerWithBus(summing::BusId bus);
    void unregisterFromBus();
    void cacheParameterValues();
    void readParametersForBlock() noexcept;
    void applyRemoteParameter(summing::GlobalParamId parameter, float value);
    void updateVuInput(const juce::AudioBuffer<float>& buffer) noexcept;
    void updateVuOutput(const juce::AudioBuffer<float>& buffer) noexcept;

    /** Ganancias efectivas del modo activo:
          - Mix Bus: los dos knobs de esa instancia (INPUT y OUTPUT).
          - Bus A-D: 0 dB (valores medidos por defecto; sus knobs estan ocultos).
        DRIVE y WIDTH ya no existen como controles: son constantes del DSP
        (SummingDSP::fixedDriveDb / fixedStereoWidth). */
    void currentGains(float& inputTrimDb, float& outputGainDb) const noexcept;
    static summing::BusId busForModeIndex(int index) noexcept;

    /** Factor (1, 2, 4 u 8) que corresponde a un indice del selector Off/2x/4x/8x. */
    static int oversamplingMultiplierForIndex(int index) noexcept;

    /** Latencia maxima entre las cinco cadenas, redondeada a muestras. */
    int chainLatencySamples() const noexcept;

    summing::GlobalParameterManager* manager{ nullptr };
    summing::AnalysisBundle analysis;
    std::array<summing::SummingDSP, static_cast<size_t>(summing::numBuses)> chains;

    std::atomic<int> modeIndex{ 4 };          // 4 = Mix Bus (modo por defecto)
    std::atomic<int> pendingModeIndex{ 4 };
    std::atomic<summing::BusId> currentBus{ summing::BusId::mixBus };
    std::atomic<bool> analysisLoaded{ false };
    std::atomic<bool> applyingRemoteChange{ false };

    /** Factor de oversampling en uso (1 = Off, 2 = 2x, 4 = 4x, 8 = 8x). */
    std::atomic<int> currentOversamplingMultiplier{ 4 };

    /** true desde el final de prepareToPlay hasta releaseResources: indica que
        las cadenas existen y se pueden reconstruir. Antes de preparar solo se
        guarda el indice, y prepareToPlay prepara con ese factor. */
    std::atomic<bool> prepared{ false };

    /** Protege la reconstruccion del oversampling (hilo de mensajes) frente al
        hilo de audio. prepareToPlay y setOversamplingMode toman el lock completo;
        processBlock y processBlockBypassed usan try-lock y, si falla, dejan el
        bloque seco en lugar de tocar una cadena a medio reconstruir. */
    juce::SpinLock processingConfigLock;

    std::atomic<float>* driveValue{ nullptr };
    std::atomic<float>* inputTrimValue{ nullptr };
    std::atomic<float>* outputGainValue{ nullptr };
    std::atomic<float>* globalPowerValue{ nullptr };    // 1 = PWR encendido (procesando), 0 = PWR apagado (bypass)

    // Parametros conservados en el APVTS pero ignorados por el DSP (valores medidos).
    std::atomic<float>* eqGainValue{ nullptr };
    std::atomic<float>* hfBoostValue{ nullptr };
    std::atomic<float>* mfBoostValue{ nullptr };
    std::atomic<float>* crosstalkValue{ nullptr };
    std::atomic<float>* widthValue{ nullptr };
    std::atomic<float>* glueValue{ nullptr };
    std::atomic<float>* hpFrequencyValue{ nullptr };
    std::atomic<float>* hpGainValue{ nullptr };

    double currentSampleRate{ 48000.0 };
    int currentBlockSize{ 512 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SummingAudioProcessor)
};