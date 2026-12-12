#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "UiSettings.h"

// Panel completo del plugin (tamaño lógico fijo 560 x 664), construido SOLO con
// componentes de ASaudioUI. El editor lo escala con una transformación según
// "Window size". Un único Timer alimenta el goniómetro y la correlación con los
// datos que publica el procesador.
class PluginPanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int baseWidth = 560;
    static constexpr int baseHeight = 664;

    PluginPanel (MidSideVolumeAudioProcessor& processor,
                 UiSettings& settings,
                 asaudio::ASaudioLookAndFeel& lookAndFeel,
                 std::function<void (float)> zoomChanged);
    ~PluginPanel() override;

    void resized() override;

private:
    using APVTS = juce::AudioProcessorValueTreeState;

    void timerCallback() override;
    void applyTheme (const juce::String& name);
    asaudio::ASGroupFrame& addFrame (juce::Rectangle<int> frameRect, const juce::String& plate);
    void place (juce::Component& c, int x, int y);

    MidSideVolumeAudioProcessor& processor;
    UiSettings& settings;
    asaudio::ASaudioLookAndFeel& laf;
    std::function<void (float)> onZoomChanged;

    // ---- orden importante: componentes primero, attachments al final (se destruyen antes) ----
    asaudio::ASPanel panel;
    asaudio::ASSettingsPanel settingsPanel;
    std::vector<std::unique_ptr<asaudio::ASGroupFrame>> frames;

    asaudio::ASFader midFader  { "Mid" };
    asaudio::ASFader sideFader { "Side" };
    asaudio::ASGoniometer gonio { "Goniometer" };
    asaudio::ASLedCorrelation correlation { "Correlation" };
    asaudio::ASBipolarKnob panKnob { "Pan" };
    asaudio::ASKnob monoKnob   { "Mono Maker" };
    asaudio::ASKnob outputKnob { "Output" };

    asaudio::ASDropdown panLawDropdown;     // fila extra de ajustes: Pan law

    std::array<float, MidSideVolumeAudioProcessor::goniometerBufferSize> scopeL {}, scopeR {};
    int lastReadIndex = 0;

    std::unique_ptr<APVTS::SliderAttachment> aMid, aSide, aPan, aMono, aOutput;
    std::unique_ptr<APVTS::ComboBoxAttachment> aPanLaw;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginPanel)
};
