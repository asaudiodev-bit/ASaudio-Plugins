#pragma once

#include "GUI/BusLinkIndicator.h"

#include "Communication/GlobalParameterManager.h"

#include <ASaudioUI/ASaudioUI.h>

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>

class SummingAudioProcessor;

/** Knob que hereda de asaudio::ASKnob y permite reaccionar ANTES de que el
    valor se publique al parametro.

    En juce::Slider::setValue el orden es: owner.valueChanged() y despues
    handleAsyncUpdate(), que es donde el SliderParameterAttachment escribe el
    parametro. Enganchando en valueChanged() el cambio acompanante (OUTPUT)
    se escribe antes que el propio parametro (INPUT), de modo que no existe
    ningun bloque de audio con INPUT ya movido y OUTPUT todavia sin mover.
    Eso es lo que causaba el pico/plop del GAIN COMP al hacer doble clic. */
class SummingKnob : public asaudio::ASKnob
{
public:
    using asaudio::ASKnob::ASKnob;

    /** Se invoca al inicio de valueChanged(), con el valor nuevo. */
    std::function<void(double)> onValueWillChange;

    void valueChanged() override
    {
        if (onValueWillChange != nullptr)
            onValueWillChange(getValue());

        asaudio::ASKnob::valueChanged();
    }
};

/** Enlaza el knob OUTPUT con el parametro "output_gain" mostrando la ganancia
    de salida EFECTIVA.

    Con GAIN COMP activo el DSP aplica  OUTPUT(param) - INPUT.  El knob muestra
    justo ese valor (parametro - INPUT), asi que al bajar INPUT -3 dB el knob
    OUTPUT sube +3 dB a la vista, y si el usuario lo mueve el parametro guarda
    "knob + INPUT": el ajuste fino de OUTPUT queda independiente de INPUT.
    Sin GAIN COMP el knob muestra el parametro tal cual.

    Todo es solo visual y de edicion: la compensacion real la hace el DSP, por
    eso funciona igual con el editor cerrado o con automatizacion de INPUT.
    Reemplaza al SliderAttachment de OUTPUT (gestos de host incluidos). */
class OutputGainBinding : private juce::Slider::Listener
{
public:
    OutputGainBinding(juce::AudioProcessorValueTreeState& state,
        juce::Slider& sliderToBind,
        std::function<bool()> isCompEnabled)
        : slider(sliderToBind),
        compEnabled(std::move(isCompEnabled)),
        outputParam(state.getParameter("output_gain")),
        inputValue(state.getRawParameterValue("input_trim"))
    {
        jassert(outputParam != nullptr && inputValue != nullptr);

        const auto range = outputParam->getNormalisableRange();
        slider.setRange(static_cast<double> (range.start),
            static_cast<double> (range.end),
            static_cast<double> (range.interval));

        attachment = std::make_unique<juce::ParameterAttachment>(
            *outputParam, [this](float) { refresh(); });

        slider.addListener(this);
        attachment->sendInitialUpdate();
    }

    ~OutputGainBinding() override { slider.removeListener(this); }

    /** Recalcula lo que muestra el knob con el INPUT actual del parametro. */
    void refresh()
    {
        refresh(static_cast<double> (inputValue->load(std::memory_order_relaxed)));
    }

    /** Igual, pero con un INPUT dado (el knob INPUT avisa ANTES de publicar su
        parametro, asi OUTPUT se mueve en el mismo instante). */
    void refresh(double inputDb)
    {
        if (applyingUserChange)
            return;

        const auto offsetDb = static_cast<double> (outputParam->convertFrom0to1(outputParam->getValue()));
        const auto comp = compEnabled();
        const auto range = slider.getRange();

        // Doble clic = volver al neutro: sin comp 0 dB; con comp, el desplazamiento
        // 0 (el knob queda en -INPUT, o sea la compensacion pura).
        slider.setDoubleClickReturnValue(true, range.clipValue(comp ? -inputDb : 0.0));

        if (dragging)
            return;

        const auto shown = range.clipValue(comp ? offsetDb - inputDb : offsetDb);

        if (std::abs(slider.getValue() - shown) > 1.0e-6)
        {
            slider.setValue(shown, juce::dontSendNotification);

            // Con dontSendNotification JUCE NO llama a valueChanged(), y es ahi
            // donde ASKnob refresca la casilla de valor bajo el knob. Sin esta
            // llamada, cuando OUTPUT sigue a INPUT (GAIN COMP) el dial se mueve
            // pero el texto se queda viejo/vacio. Solo es un hook de la UI: no
            // notifica a los listeners, asi que no hay realimentacion.
            slider.valueChanged();
        }
    }

private:
    void sliderValueChanged(juce::Slider*) override
    {
        if (applyingUserChange)
            return;

        const auto inputDb = static_cast<double> (inputValue->load(std::memory_order_relaxed));
        const auto shown = slider.getValue();
        const auto offsetDb = compEnabled() ? shown + inputDb : shown;

        const auto limits = outputParam->getNormalisableRange();
        const auto clamped = juce::jlimit(limits.start, limits.end, static_cast<float> (offsetDb));

        {
            const juce::ScopedValueSetter<bool> guard(applyingUserChange, true);

            if (dragging)
                attachment->setValueAsPartOfGesture(clamped);
            else
                attachment->setValueAsCompleteGesture(clamped);
        }

        // Si el desplazamiento se recorto al rango del parametro, el knob se
        // ajusta a lo que realmente quedo aplicado.
        refresh(inputDb);
    }

    void sliderDragStarted(juce::Slider*) override
    {
        dragging = true;
        attachment->beginGesture();
    }

    void sliderDragEnded(juce::Slider*) override
    {
        attachment->endGesture();
        dragging = false;
        refresh();
    }

    juce::Slider& slider;
    std::function<bool()> compEnabled;
    juce::RangedAudioParameter* outputParam{ nullptr };
    std::atomic<float>* inputValue{ nullptr };
    std::unique_ptr<juce::ParameterAttachment> attachment;
    bool dragging{ false };
    bool applyingUserChange{ false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OutputGainBinding)
};

/** Editor ASaudio del Summing.

    Estructura:
      - MIX (ancho 688 x alto 522): dos columnas
          Columna izquierda: MODE (selector de bus) + OUTPUT (knobs Input, Output)
          Columna derecha: METER (2 LedMeter IN/OUT + switches LINK y PWR debajo)
      - BUS A-D (ancho 440 x alto 536): una columna
          Header -> MODE (selector, ancho completo) -> METER (2 LedMeter lado a lado)

    El PWR (bypass global) y LINK (enlace Input -> Output) viven debajo de los
    vumetros, dentro del marco METER de MIX; en BUS A-D no se muestran.
    El estado del enlace entre instancias (A B C D M) se muestra en el panel de
    ajustes, en la fila informativa "Bus link".

    Todos los controles, marcos, placas, medidores y el fondo/encabezado/tornillos
    salen de la biblioteca compartida ASaudioUI (asaudio::ASPanel, ASGroupFrame,
    ASSegmentedSelector, ASKnob, ASLedMeter, ASToggleSwitch).

    El contenido vive en un componente interno y se escala con
    una transformacion segun "Window size" (75 / 100 / 125 / 150 %).

    Un unico timer a 30 Hz lee los niveles del procesador y avanza la balistica.
    Escucha GlobalParameterManager::Listener para actualizar el estado de enlace.
*/
class SummingAudioProcessorEditor final : public juce::AudioProcessorEditor,
    private juce::Timer,
    private summing::GlobalParameterManager::Listener
{
public:
    explicit SummingAudioProcessorEditor(SummingAudioProcessor& processorToUse);
    ~SummingAudioProcessorEditor() override;

    void paint(juce::Graphics& graphics) override;
    void resized() override;

    /** Clic en un medidor: resetea los dos a la vez (numero, lampara y barras). */
    void mouseDown(const juce::MouseEvent& event) override;

    /** Escala de la interfaz: 0.75, 1.0, 1.25 o 1.5. */
    void setInterfaceScale(float newScale);

private:
    void timerCallback() override;
    void layoutContent();
    void layoutMix();
    void layoutBus();

    // GlobalParameterManager::Listener
    void globalParameterChanged(summing::GlobalParamId parameter, float value) override;
    void activeBusesChanged(std::uint32_t mask) override;

    /** Atenua y bloquea INPUT/OUTPUT cuando PWR esta apagado. */
    void updatePowerDependentControls(bool isPowered);

    /** Aplica el tema (0 = DEFAULT, 1 = BLACK) a este editor y a su LookAndFeel. */
    void applyThemeIndex(int themeIndex);

    // Dimensiones base segun modo.
    static constexpr int baseWidthMix = 688;   // MIX: dos columnas compactas
    static constexpr int baseWidthBus = 440;   // BUS A-D: una columna estrecha
    static constexpr int baseHeightMix = 522;  // Alto MIX (marcos terminan en y=486; 36 px libres abajo para los tornillos)
    static constexpr int baseHeightBus = 536;  // Alto BUS (marco METER termina en y=500; 36 px libres abajo)
    static constexpr int headerHeight = asaudio::ASPanel::headerHeight;          // 58
    static constexpr int plateOverhang = asaudio::ASGroupFrame::plateOverhang;    // 12

    int getBaseWidth()  const noexcept { return (currentMode == 4) ? baseWidthMix : baseWidthBus; }
    int getBaseHeight() const noexcept { return (currentMode == 4) ? baseHeightMix : baseHeightBus; }

    SummingAudioProcessor& processor;

    /** Bootstrap tipografico: registra las tres fuentes oficiales de ASaudioUI
        en su constructor, que corre ANTES de construir cualquier componente de
        la biblioteca (los miembros se inicializan en orden de declaracion).
        No se puede hacer solo en el cuerpo del constructor del editor porque
        para entonces los componentes ya existen. */
    struct FontsBootstrap
    {
        FontsBootstrap();
    };

    FontsBootstrap fontsBootstrap;

    asaudio::ASaudioLookAndFeel lookAndFeel;

    // Contenedor logico (recibe la transformacion de escala).
    juce::Component content;

    // Panel ASaudioUI: fondo, textura, 4 tornillos y encabezado con marca,
    // nombre del plugin y GearButton (se reposiciona en resized()).
    asaudio::ASPanel panel;

    // Marcos con placa.
    asaudio::ASGroupFrame modeFrame;
    asaudio::ASGroupFrame gainFrame;     // Marco OUTPUT (knobs). Solo visible en MIX
    asaudio::ASGroupFrame metersFrame;

    asaudio::ASSegmentedSelector modeSelector;

    // PWR: bypass global (compartido entre instancias). Vive bajo el vumetro OUT
    // dentro del marco METER de MIX; en BUS A-D queda oculto.
    asaudio::ASToggleSwitch pwrSwitch{ asaudio::style::names::power };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> pwrAttachment;

    // LINK: enlaza Input con Output (si Input baja X dB, Output sube X dB).
    // Solo visible en MIX, bajo el vumetro IN. No es parametro del APVTS: es un ajuste
    // de UI persistido en el estado del plugin.
    asaudio::ASToggleSwitch gainCompSwitch{ asaudio::style::names::link };

    SummingKnob inputKnob{ "Input" };
    SummingKnob outputKnob{ "Output" };

    asaudio::ASLedMeter inputMeter{ "IN" };
    asaudio::ASLedMeter outputMeter{ "OUT" };

    // Los attachments se declaran DESPUES de los controles para que se
    // destruyan antes que ellos.
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> inputAttachment;
    std::unique_ptr<OutputGainBinding> outputBinding;

    // Filas extra del panel de ajustes (Noise floor y Bus link): se declaran ANTES
    // del panel, que los aloja como filas custom.
    asaudio::ASCheckbox noiseFloorCheckbox;
    summing::BusLinkIndicator busLinkIndicator;

    // Panel de ajustes de la libreria (el mismo que usan los demas plugins ASaudio).
    asaudio::ASSettingsPanel settingsPanel;

    /** Necesario para que funcionen los tooltips del GearButton y del Dropdown.
        Declarado al final para que se destruya antes que el resto del editor. */
    juce::TooltipWindow tooltipWindow{ this, 700 };

    float interfaceScale{ 1.0f };
    int currentMode{ 0 };
    int lastMode{ -1 };

    /** Ultimo bus con el que este editor se registro en GlobalParameterManager.
        El procesador actualiza currentBus en su propio timer, asi que el aviso
        se hace desde aqui (no al cambiar el indice de modo) para no registrar
        el editor en un bus que aun no esta activo. */
    int lastRegisteredBus{ -1 };

    /** Ultimo estado de PWR aplicado a INPUT/OUTPUT (sincronizacion). */
    bool lastPowerState{ true };


    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SummingAudioProcessorEditor)
};