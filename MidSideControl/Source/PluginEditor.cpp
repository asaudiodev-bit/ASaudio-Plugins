#include "PluginProcessor.h"
#include "PluginEditor.h"

EmbeddedFonts::EmbeddedFonts()
{
    // Forma estandar de ASaudioUI: los tres .ttf de la libreria embebidos en BinaryData.
    asaudio::Fonts::loadEmbedded (BinaryData::getNamedResource);
}

//==============================================================================
MidSideVolumeAudioProcessorEditor::MidSideVolumeAudioProcessorEditor (MidSideVolumeAudioProcessor& p)
    : AudioProcessorEditor (&p),
      audioProcessor (p),
      settings (p.apvts.state),
      panel (p, settings, lookAndFeel, [this] (float z) { applyZoom (z); })
{
    setLookAndFeel (&lookAndFeel);
    lookAndFeel.setTheme (asaudio::Theme::byName (settings.getTheme()));

    addAndMakeVisible (panel);
    setResizable (false, false);
    applyZoom (settings.getZoom());
}

MidSideVolumeAudioProcessorEditor::~MidSideVolumeAudioProcessorEditor()
{
    setLookAndFeel (nullptr);
}

void MidSideVolumeAudioProcessorEditor::applyZoom (float zoom)
{
    // Zoom por transformacion (no setScaleFactor) para no pisar la escala que pueda poner el host.
    panel.setBounds (0, 0, PluginPanel::baseWidth, PluginPanel::baseHeight);
    asaudio::style::applyZoom (*this, { &panel }, PluginPanel::baseWidth, PluginPanel::baseHeight, zoom);
}
