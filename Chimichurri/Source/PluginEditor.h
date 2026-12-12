#pragma once

#include "PluginProcessor.h"

#include <ASaudioUI/ASaudioUI.h>

#include <cmath>
#include <memory>
#include <vector>

//==============================================================================
/**
    Editor de Chimirriqui construido con los componentes de ASaudioUI.

    Los controles no conocen los parametros: cada uno se vincula con su
    attachment dentro del editor.

    El panel de ajustes (ASaudioUI::ASSettingsPanel) se abre con la ruedita del
    encabezado y muestra solo las filas que este plugin usa: tamano de ventana,
    tema, medidor (METER), sobremuestreo y headroom (la lampara de clip esta
    siempre activa).
*/
class ChimirriquiAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                              private juce::Timer
{
public:
    //==============================================================================
    explicit ChimirriquiAudioProcessorEditor (ChimirriquiAudioProcessor&);
    ~ChimirriquiAudioProcessorEditor() override;

    //==============================================================================
    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    //==============================================================================
    using APVTS = juce::AudioProcessorValueTreeState;

    void timerCallback() override;

    void place (juce::Component& component, int x, int y);
    void addFrame (juce::Rectangle<int> frameRect,
                   const juce::String& plateText,
                   bool brass);

    /** Aplica tema, zoom y burbujas guardados en el estado de UI del procesador. */
    void applyUiSettings();

    /** PWR: efecto estandar de ASaudioUI (controles atenuados, vumetros apagados). */
    void applyPowerState (bool on);

    /** Con GAIN COMP activo, mueve OUTPUT en sentido contrario al SAL segun
        una curva no lineal (ver gainCompOutputOffset). OUTPUT sigue siendo
        libre: el usuario puede moverlo. */
    void nudgeOutput (float deltaDb);

    /** Referencia de nombres: cada condimento y el parametro tecnico que hay
        detras, ordenados de menos a mas saturacion. */
    void showNameHelp();

    /** Contenido del panel de ayuda (se muestra en un CallOutBox). */
    std::unique_ptr<juce::Component> makeHelpContent (const juce::String& text);

    /** Coloca el boton de ayuda dentro del modal de ajustes (misma geometria
        que usa ASSettingsPanel para sus filas). */
    void layoutHelpButton();

    //==============================================================================
    ChimirriquiAudioProcessor& processorRef;

    // Orden importante: look&feel y componentes primero; attachments al final
    // (asi se destruyen antes que los controles a los que apuntan).
    asaudio::ASaudioLookAndFeel lnf { asaudio::Theme::defaultTheme() };
    asaudio::ASPanel panel;
    asaudio::ASSettingsPanel settings;
    std::vector<std::unique_ptr<asaudio::ASGroupFrame>> frames;

    asaudio::ASKnob        drive     { "Sal" };
    asaudio::ASBipolarKnob character { "Laurel" };
    asaudio::ASKnob        tone      { "Aceite/Vinagre" };
    asaudio::ASKnob        lowCut    { "Filtro" };
    asaudio::ASKnob        output    { "Output" };
    asaudio::ASKnob        mix       { "Chimi" };

    asaudio::ASRotarySwitch mode { "Mode", { "Perejil", "Oregano", "Pimenton", "Ajo", "Aji" } };
    asaudio::ASToggleSwitch gainComp { "LINK" };
    asaudio::ASToggleSwitch pwr      { "PWR" };
    asaudio::ASPushButton   helpButton { "INFO", asaudio::ASPushButton::Type::momentary };

    // Knob chico para HEADROOM (Settings). Usa el componente de la libreria.
    asaudio::ASSettingKnob headroom;

    // Los medidores son de 84 x 311: se escalan dentro de un contenedor para
    // que entren en la fila sin tocar la biblioteca.
    juce::Component inputMeterHolder, outputMeterHolder;
    asaudio::ASLedMeter inputMeter  { "IN" };
    asaudio::ASLedMeter outputMeter { "OUT" };

    std::unique_ptr<APVTS::SliderAttachment>   aMode, aDrive, aCharacter, aTone,
                                               aLowCut, aMix, aOutput;
    std::unique_ptr<APVTS::ButtonAttachment>   aGainComp, aPower;
    std::unique_ptr<APVTS::ComboBoxAttachment> aOversamplingPanel;
    std::unique_ptr<APVTS::SliderAttachment>   aHeadroom;

    double lastMeterTime = 0.0;
    float  lastDriveDb = 0.0f;
    bool   outputTrackingReady = false;
    bool   lastPowered = true;   // ultimo estado de PWR aplicado a la interfaz
    int    meterModeIndex = 0;   // 0 = RMS (default), 1 = PEAK, 2 = RMS+PEAK

    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChimirriquiAudioProcessorEditor)
};
