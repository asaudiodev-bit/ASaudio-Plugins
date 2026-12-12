#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "UiSettings.h"
#include "PluginPanel.h"

// Registra las tipografias embebidas de ASaudioUI (Barlow Condensed + Bodoni Moda). Va como PRIMER miembro del
// editor para que ya esten registradas cuando se construyen los componentes (los anchos de texto las usan).
struct EmbeddedFonts
{
    EmbeddedFonts();
};

// Editor del plugin: solo hospeda el PluginPanel (tamaño lógico fijo) y lo
// escala según el ajuste "Window size" (75 / 100 / 125 / 150 %).
class MidSideVolumeAudioProcessorEditor : public juce::AudioProcessorEditor
{
public:
    explicit MidSideVolumeAudioProcessorEditor (MidSideVolumeAudioProcessor&);
    ~MidSideVolumeAudioProcessorEditor() override;

    void paint (juce::Graphics&) override {}      // todo lo dibuja el panel

private:
    void applyZoom (float zoom);

    MidSideVolumeAudioProcessor& audioProcessor;

    EmbeddedFonts embeddedFonts;                  // primero: ver arriba
    asaudio::ASaudioLookAndFeel lookAndFeel;
    UiSettings settings;
    PluginPanel panel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidSideVolumeAudioProcessorEditor)
};
