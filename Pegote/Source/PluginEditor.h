#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

// Fila chica "Etiqueta valor (dial)" para colgar un ASSettingKnob fuera del panel de ajustes.
// El knob queda pegado al nombre: la distancia nombre -> knob es fija (gap) y la misma en todas las filas.
// Para que los diales de varias filas queden alineados en vertical, pasarle a fit() el mismo ancho de columna
// (el mayor naturalLabelWidth() de todas las filas): cada fila deja entonces 'gap' px despues del nombre MAS LARGO.
// El knob es publico: el editor le pone el SliderAttachment.
// fit() ajusta el ancho de la fila al texto del nombre: llamarlo cuando las fuentes ya estan registradas.
class LabeledSettingKnob : public juce::Component
{
public:
    static constexpr int rowHeight = 26;
    static constexpr int knobWidth = 78;        // 30 px del dial + 48 px para el texto del valor (alineado a la derecha, pegado al dial)
    static constexpr int gap = 2;               // distancia entre el final del nombre y el knob

    explicit LabeledSettingKnob (const juce::String& labelText) : label (labelText)
    {
        addAndMakeVisible (knob);
        knob.setSize (knobWidth, rowHeight);
        fit();
    }

    // ancho del texto del nombre con la fuente actual
    int naturalLabelWidth() const { return (int) std::ceil (juce::GlyphArrangement::getStringBounds (labelFont(), label).getWidth()); }

    // labelColumnWidth: ancho de columna del nombre (0 = el del propio texto)
    void fit (int labelColumnWidth = 0)
    {
        column = labelColumnWidth;
        setSize (columnWidth() + gap + knobWidth, rowHeight);
        resized();                              // por si el tamano no cambio y JUCE no lo llama
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = asaudio::ASaudioLookAndFeel::themeOf (*this);
        g.setFont (labelFont());
        g.setColour (t.ink);
        g.drawText (label, 0, 0, knob.getX(), getHeight(), juce::Justification::centredLeft, false);
    }

    void resized() override { knob.setBounds (columnWidth() + gap, (getHeight() - rowHeight) / 2, knobWidth, rowHeight); }
    void lookAndFeelChanged() override { repaint(); }

    asaudio::ASSettingKnob knob;

private:
    static juce::Font labelFont() { return asaudio::Fonts::label (15.0f, true, 0.12f); }
    int columnWidth() const { return juce::jmax (naturalLabelWidth(), column); }

    juce::String label;
    int column = 0;
};

// Rotulo de los controles de la fila Controls. Lo dibuja el editor (en vez de cada control) para que Threshold, Ratio,
// Attack y Release tengan EXACTAMENTE el mismo tipo, tamano y alto: ASKnob y ASRotarySwitch dibujan el suyo con
// fuente y caja distintas. Misma tipografia que el rotulo superior de ASRotarySwitch. No captura el mouse.
class ControlCaption : public juce::Component
{
public:
    static constexpr int captionWidth = 140, captionHeight = 22;

    explicit ControlCaption (const juce::String& t) : text (t)
    {
        setInterceptsMouseClicks (false, false);
        setSize (captionWidth, captionHeight);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& th = asaudio::ASaudioLookAndFeel::themeOf (*this);
        g.setFont (asaudio::Fonts::label (16.0f, true, 0.12f));
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.drawText (text, getLocalBounds().translated (0, 1), juce::Justification::centredTop, false);
        g.setColour (th.ink);
        g.drawText (text, getLocalBounds(), juce::Justification::centredTop, false);
    }

    void lookAndFeelChanged() override { repaint(); }

private:
    juce::String text;
};

// Interfaz de Pegote construida SOLO con componentes de ASaudioUI. Un unico Timer (60 Hz) alimenta
// los medidores y la curva de transferencia con los datos que publica el procesador.
//
//   +---------------------------------+ +-----------+
//   | Controls                        | |   Meter   |
//   | Threshold Ratio Attack Release  | |           |
//   +---------------------+-----------+ |  IN   OUT |
//   | Compression         | Output    | |           |
//   | [curva]      [GR]   | Makeup    | |           |
//   | Knee                | Mix       | |           |
//   | SC-HPF              |           | |    PWR    |
//   +---------------------+-----------+ +-----------+
class BusCompAudioProcessorEditor : public juce::AudioProcessorEditor,
                                    private juce::Timer
{
public:
    explicit BusCompAudioProcessorEditor (BusCompAudioProcessor&);
    ~BusCompAudioProcessorEditor() override;

    void resized() override;

private:
    using APVTS = juce::AudioProcessorValueTreeState;

    void timerCallback() override;
    void place (juce::Component&, int x, int y);
    asaudio::ASGroupFrame& addFrame (juce::Rectangle<int>, const juce::String& plate, bool brass);
    void applyUiSettings();                     // lee el ValueTree de UI y aplica tema / zoom / estilo / modo de medidor
    void applyPowerState (bool on);             // PWR: efecto estandar ASaudio (controles atenuados, vumetros apagados)
    void feedLedMeter (asaudio::ASLedMeter&, const BusCompAudioProcessor::ChannelLevels&, float dt) const;

    BusCompAudioProcessor& proc;

    // ---- orden importante: componentes primero, attachments al final (se destruyen antes) ----
    asaudio::ASaudioLookAndFeel lnf;
    asaudio::ASPanel panel;
    asaudio::ASSettingsPanel settings;
    LabeledSettingKnob kneeRow { "Knee" };      // debajo de la curva de transferencia, en el marco Compression (parametro "knee")
    LabeledSettingKnob scHpfRow { "SC-HPF" };   // debajo de Knee: pasa alto del sidechain (parametro "scHpf")
    std::vector<std::unique_ptr<asaudio::ASGroupFrame>> frames;

    asaudio::ASLedMeter meterIn { "IN" }, meterOut { "OUT" };
    asaudio::ASGainReduction meterGr { "GR" };           // junto a la curva, de su misma altura
    asaudio::ASTransferCurve curve { asaudio::ASTransferCurve::Profile::compressor, "Transfer Curve" };

    asaudio::ASKnob threshold { "Threshold" }, makeup { "Output" }, mix { "Mix" };
    asaudio::ASRotarySwitch ratio   { "Ratio",       { "2:1", "4:1", "10:1" } };
    asaudio::ASRotarySwitch attack  { "Attack (ms)", { ".1", ".3", "1", "3", "10", "30" } };
    asaudio::ASRotarySwitch release { "Release (s)", { ".1", ".3", ".6", "1.2", "AUTO" } };
    ControlCaption capThreshold { "Threshold" }, capRatio { "Ratio" }, capAttack { "Attack (ms)" }, capRelease { "Release (s)" };
    asaudio::ASToggleSwitch pwr { "PWR" };              // el color esta siempre activo: no tiene control

    // parametros leidos desde el Timer y desde la funcion de la curva (atomics, sin bloqueos)
    std::atomic<float>* pCompIn    = nullptr;
    std::atomic<float>* pThreshold = nullptr;
    std::atomic<float>* pRatio     = nullptr;
    std::atomic<float>* pMakeup    = nullptr;
    std::atomic<float>* pMix       = nullptr;
    std::atomic<float>* pKnee      = nullptr;

    bool  lastPowered = true;                   // ultimo estado de PWR aplicado a la interfaz
    int   meterMode = 1;                        // 0 RMS, 1 PEAK (defecto), 2 RMS+PEAK
    float grShown = 0.0f;                       // GR del texto de la curva: sube al instante, cae suave
    float lastGrText = -2.0f;
    bool  pointShown = false;
    std::array<float, 6> lastCurveParams { 1.0e9f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };

    std::unique_ptr<APVTS::SliderAttachment> aThreshold, aMakeup, aMix, aRatio, aAttack, aRelease, aKnee, aScHpf;
    std::unique_ptr<APVTS::ButtonAttachment> aPwr;
    std::unique_ptr<APVTS::ComboBoxAttachment> aOversampling;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BusCompAudioProcessorEditor)
};

