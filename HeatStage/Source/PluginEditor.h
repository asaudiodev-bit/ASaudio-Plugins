#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

// Interfaz de HeatStage construida con componentes de ASaudioUI.
//   +------------------------------------------------------------------+
//   | ASaudio                       HeatStage                          |
//   | TYPE  [A][B][C][D][E][F][G]                                      |
//   | MODE  [1][2]                                    SPEED [7.5][15][30]|
//   | +-------- DRIVE --------+  +--------- METER ---------+            |
//   | |    TRANSFER curve    |  |   IN meter  OUT meter   |            |
//   | +----------------------+  +-------------------------+            |
//   | +------------------------- CONTROLS ---------------------------+ |
//   | |   INPUT    BIAS    TONE    MIX    OUTPUT                    | |
//   | +-------------------------------------------------------------+ |
//   |                      [ LINK ]                                    |
//   +------------------------------------------------------------------+
// Drive fijo en 5 (sin control). La ruedita del panel abre los ajustes: oversampling, estilo de la curva
// (INK/PHOSPHOR), tema, sensibilidad del motor (0/-6/-12/-18 dB) y HEADROOM.
// La sensibilidad es un ajuste interno: sube el drive a la rama procesada y compensa el makeup con el
// mismo dB, sin tocar el knob OUTPUT.
// LINK (switch): mover INPUT mueve OUTPUT el mismo dB al reves (el nivel no cambia, solo la saturacion).
// Mover OUTPUT nunca mueve INPUT. El enlace es solo de la interfaz; el motor no compensa nada.
// Un unico Timer (30 Hz) alimenta los medidores y la curva.
class SatEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SatEditor(SatProcessor&);
    ~SatEditor() override;
    void resized() override;

private:
    static constexpr int kMaxModes = 6;
    static constexpr int kBaseW = 870, kBaseH = 640;

    // ASKnob no avisa de los cambios de valor (su valueChanged() no llama a juce::Slider::valueChanged(),
    // asi que onValueChange no sirve). Este adaptador avisa SOLO cuando el cambio viene de una interaccion
    // del usuario (arrastre, rueda, teclado o doble clic): nunca de la automatizacion ni de la carga de estado.
    class UserKnob final : public asaudio::ASKnob
    {
    public:
        using asaudio::ASKnob::ASKnob;
        std::function<void (double)> onUserChange;          // argumento: delta en unidades del slider (dB)

        void mouseDrag (const juce::MouseEvent& e) override               { const double b = getValue(); asaudio::ASKnob::mouseDrag (e); notify (b); }
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
                                                                          { const double b = getValue(); asaudio::ASKnob::mouseWheelMove (e, w); notify (b); }
        bool keyPressed (const juce::KeyPress& k) override                { const double b = getValue(); const bool used = asaudio::ASKnob::keyPressed (k); if (used) notify (b); return used; }
        void mouseDoubleClick (const juce::MouseEvent& e) override        { const double b = getValue(); asaudio::ASKnob::mouseDoubleClick (e); notify (b); }

    private:
        void notify (double before) { if (onUserChange != nullptr && getValue() != before) onUserChange (getValue() - before); }
    };

    // Rotulo de texto dibujado como los rotulos de ASKnob/ASToggleSwitch:
    // sombra negra a +1 px y luego el texto en ink (mismo aspecto grabado).
    class TagLabel final : public juce::Label
    {
    public:
        void paint (juce::Graphics& g) override
        {
            const auto txt = getText();
            if (txt.isEmpty()) return;
            const auto r = getLocalBounds();
            g.setFont (getFont());
            g.setColour (juce::Colours::black.withAlpha (0.55f));
            g.drawText (txt, r.translated (0, 1), juce::Justification::centred, false);
            g.setColour (findColour (juce::Label::textColourId));
            g.drawText (txt, r, juce::Justification::centred, false);
        }
    };

    void timerCallback() override;
    void showVoicing(int voicingIndex);
    void setChoice(const char* paramId, int index);
    int currentVoicing() const;
    void updateCurve();                                  // refresca la funcion de la curva si cambiaron los parametros
    void applyPowerState(bool on);                       // PWR abajo: efecto estandar de ASaudioUI (controles atenuados, vumetros y curva apagados)
    void applyUiSettings();                              // tema, estilo de curva y escala desde el estado "UI"
    void applyZoom(float zoom);                          // tamano de la ventana por transformacion (75..150 %)
    bool linkOn() const;                                 // switch LINK activado
    void linkOutputToInput(double deltaDb);              // mueve Output el mismo dB al reves

private:
    // Fila del modal: sensibilidad del motor (0 / -6 / -12 / -18 dB) + knob Headroom, en una linea de 200x26.
    struct CalibrationRow final : juce::Component
    {
        CalibrationRow()
        {
            sens.setItems ({ "0", "-6", "-12", "-18" }, 0);          // por defecto 0 dB
            sens.setTooltip ("Sensitivity: input drive into the saturator. The output is compensated "
                             "internally by the same amount (OUTPUT is not touched).");
            sens.onChange = [this] { if (onSensChange != nullptr) onSensChange (sensDb()); };
            addAndMakeVisible (sens);
            setSize (200, 26);
        }

        static float optionDb (int index) noexcept
        {
            const float opts[4] = { 0.0f, -6.0f, -12.0f, -18.0f };
            return opts[juce::jlimit (0, 3, index)];
        }

        float sensDb() const noexcept { return optionDb (sens.getSelectedItemIndex()); }

        void setSensDb (float db)                                    // carga de estado: sin notificar
        {
            int best = 0; float dist = 1.0e9f;
            for (int i = 0; i < 4; ++i)
            {
                const float e = std::fabs (optionDb (i) - db);
                if (e < dist) { dist = e; best = i; }
            }
            sens.setSelectedItemIndex (best, juce::dontSendNotification);
        }

        void setKnob (asaudio::ASSettingKnob& k)
        {
            headroomKnob = &k;
            addAndMakeVisible (k);
            resized();
        }

        void resized() override
        {
            sens.setBounds (0, 2, 116, 22);
            if (headroomKnob != nullptr)
                headroomKnob->setBounds (122, 0, 78, 26);
        }

        asaudio::ASSettingKnob* headroomKnob = nullptr;
        asaudio::ASSegmentedSelector sens;
        std::function<void (float)> onSensChange;
    };
    std::unique_ptr<CalibrationRow> calibrationRow;

    SatProcessor& proc;

    // ---- orden importante: componentes primero, attachments al final (se destruyen antes) ----
    asaudio::ASaudioLookAndFeel lnf;
    asaudio::ASPanel panel;
    asaudio::ASSettingsPanel settings;                   // modal de la ruedita (hijo del editor, encima del panel)
    std::vector<std::unique_ptr<asaudio::ASGroupFrame>> frames;

    std::vector<std::unique_ptr<asaudio::ASPushButton>> modeButtons, speedButtons;
    asaudio::ASRotarySwitch typeRotary { "Type" };
    UserKnob inputKnob { "Input" }, outputKnob { "Output" };
    asaudio::ASKnob biasKnob { "Bias" }, toneKnob { "Tone" }, mixKnob { "Mix" };
    asaudio::ASSettingKnob headroomKnob { "HEADROOM" };  // knob chico: fila "Headroom" del modal
    asaudio::ASToggleSwitch linkSwitch { "LINK" };
    asaudio::ASToggleSwitch pwrSwitch { "PWR" };
    asaudio::ASLedMeter meterIn { "IN" }, meterOut { "OUT" };
    asaudio::ASTransferCurve curve { asaudio::ASTransferCurve::Profile::saturation, "" };
    TagLabel driveLabel;

    TagLabel modeLabel, speedLabel;

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboAtt  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    std::unique_ptr<SliderAtt> inputAtt, outputAtt, mixAtt, biasAtt, toneAtt, headroomAtt;
    std::unique_ptr<ButtonAtt> linkAtt;
    std::unique_ptr<ButtonAtt> pwrAtt;
    std::unique_ptr<ComboAtt> osAtt;

    // copia de la curva que dibuja ASTransferCurve (hilo de mensajes; la funcion debe ser pura).
    // Techos inicializados a 1 para que la primera evaluacion (antes del primer updateCurve) no divida por 0.
    sat::ShapeParams shownSp{ 0.0f, 1.0f, 1.0f, 2.0f, 0.0f, 0.0f, 0.0f, 1.0f, 100.0f };
    std::array<float, 11> lastCurve{};
    float shownScale = 1.0f;      // calibracion del modo (makeup de la tabla)
    float shownDc = 0.0f;         // continua que elimina el DC blocker de 20 Hz

    int shownVoicing = -1, shownSpeed = -1, shownRotaryType = -1, numModesShown = 0;
    int lastMeterMode = 0;  // modo aplicado (default RMS); sirve para detectar el cambio y resetear picos (estilo Chimichurri)
    bool lastPowered = true;  // ultimo estado aplicado del PWR (efecto estandar de ASaudioUI)
    bool speedShown = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SatEditor)
};
