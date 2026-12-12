#include "PluginEditor.h"

#if __has_include("BinaryData.h")
    #include "BinaryData.h"
    #define CHIMIRRIQUI_HAS_EMBEDDED_FONTS 1
#else
    #define CHIMIRRIQUI_HAS_EMBEDDED_FONTS 0
#endif

//==============================================================================
namespace
{
constexpr int kEditorWidth  = 900;
constexpr int kEditorHeight = 500;

// Compensacion de Gain Comp: SAL -> OUTPUT, LINEAL.
// Con GAIN COMP: SAL +3 dB -> OUTPUT -3 dB; SAL -3 dB -> OUTPUT +3 dB.
// El rango de SAL es -6..+36 dB.
inline float gainCompOutputOffset (float salDb) noexcept
{
    return -salDb;  // lineal, espejo
}

#if CHIMIRRIQUI_HAS_EMBEDDED_FONTS
juce::Typeface::Ptr loadEmbeddedFont (const char* resourceName)
{
    int size = 0;

    if (auto* data = BinaryData::getNamedResource (resourceName, size))
        return juce::Typeface::createSystemTypefaceFor (data, (size_t) size);

    return nullptr;
}
#endif
}

//==============================================================================
ChimirriquiAudioProcessorEditor::ChimirriquiAudioProcessorEditor (ChimirriquiAudioProcessor& p)
    : AudioProcessorEditor (&p),
      processorRef (p)
{
    // ----- tipografias oficiales de ASaudio (BinaryData) -----
   #if CHIMIRRIQUI_HAS_EMBEDDED_FONTS
    auto medium   = loadEmbeddedFont ("BarlowCondensedMedium_ttf");
    auto semiBold = loadEmbeddedFont ("BarlowCondensedSemiBold_ttf");
    auto brand    = loadEmbeddedFont ("BodoniModaSemiBoldItalic_ttf");

    if (semiBold != nullptr && brand != nullptr)
        asaudio::Fonts::setTypefaces (medium != nullptr ? medium : semiBold, semiBold, brand);
   #endif

    setLookAndFeel (&lnf);

    // ----- panel de fondo con encabezado ASaudio + nombre del plugin -----
    addAndMakeVisible (panel);
    panel.setPluginName ("Chimichurri");

    // El panel no captura el mouse: los clics en zonas vacias llegan al editor
    // y ahi se apaga el resplandor de seleccion. Los controles hijos siguen
    // recibiendo sus propios clics.
    panel.setInterceptsMouseClicks (false, true);

    // ----- marcos (se agregan primero para quedar debajo de los controles) -----
    addFrame ({ 16, 72, 240, 178 },  "MODE",               true);
    addFrame ({ 272, 72, 412, 178 }, "SATURATION",         true);
    addFrame ({ 16, 266, 668, 196 }, "UTILITY",            true);
    addFrame ({ 700, 72, 184, 390 }, "METER",              true);

    // ----- selector de modo -----
    mode.setSize (220, 130);
    place (mode, 26, 86);

    // ----- knobs de saturacion (mas angostos para dejar lugar al cuadro METER) -----
    // SAL ya no usa setBipolar: el 0 dB esta en ~10 hs (proporcion 0.28),
    // no en el centro. El detente bipolar quedaria en el sitio equivocado.
    drive.setSize (126, asaudio::ASKnob::cellHeight);
    character.setSize (126, asaudio::ASKnob::cellHeight);
    tone.setSize (126, asaudio::ASKnob::cellHeight);

    place (drive,     280, 88);
    place (character, 411, 88);
    place (tone,      542, 88);

    // ----- cadena de filtro/salida y mezcla (sin knob INPUT) -----
    // Orden visual: FILTRO -> CHIMI -> OUTPUT.
    // El ruteo interno no cambia: procesos -> output -> mix.
    output.setBipolar (true);

    place (lowCut,  82, 284);
    place (mix,    287, 284);
    place (output, 492, 284);

    // FILTRO: mostrar "off" en 20 Hz (minimo) en el cuadrito de valor.
    lowCut.textFromValueFunction = [] (double v) -> juce::String
    {
        return v <= 20.0 ? "off" : juce::String (juce::roundToInt (v)) + " Hz";
    };
    lowCut.valueFromTextFunction = [] (const juce::String& s) -> double
    {
        if (s.containsIgnoreCase ("off"))
            return 20.0;
        return s.getDoubleValue();
    };
    lowCut.rawTextFromValue = lowCut.textFromValueFunction;

    // ----- cuadro METER: los dos vumetros juntos y el GAIN COMP debajo -----
    constexpr float meterScale = 0.88f;
    constexpr int   meterHolderWidth  = 74;
    constexpr int   meterHolderHeight = 274;

    inputMeterHolder.setInterceptsMouseClicks (true, true);
    outputMeterHolder.setInterceptsMouseClicks (true, true);
    inputMeterHolder.addAndMakeVisible (inputMeter);
    outputMeterHolder.addAndMakeVisible (outputMeter);

    inputMeter.setTransform (juce::AffineTransform::scale (meterScale));
    outputMeter.setTransform (juce::AffineTransform::scale (meterScale));

    inputMeterHolder.setSize (meterHolderWidth, meterHolderHeight);
    outputMeterHolder.setSize (meterHolderWidth, meterHolderHeight);

    place (inputMeterHolder,  714, 84);
    place (outputMeterHolder, 796, 84);

    // Click en cualquiera de los dos holders -> resetear PICOS de AMBOS metros.
    inputMeterHolder.addMouseListener (this, true);
    outputMeterHolder.addMouseListener (this, true);

    gainComp.setSize (82, 80);
    pwr.setSize (82, 80);
    place (gainComp, 710, 368);
    place (pwr,      792, 368);

    // ----- panel de ajustes (ruedita dentada del encabezado) -----
    // Filas (orden estandar de ASaudioUI): Window size, Theme, Meter, Oversampling, Headroom.
    addChildComponent (settings);
    settings.setBounds (0, 0, kEditorWidth, kEditorHeight);
    settings.setVisibleRows (asaudio::ASSettingsPanel::windowSizeRow
                             | asaudio::ASSettingsPanel::themeRow
                             | asaudio::ASSettingsPanel::meterModeRow
                             | asaudio::ASSettingsPanel::oversamplingRow
                             | asaudio::ASSettingsPanel::customRow);

    // La lampara de clip de los vumetros esta siempre activa (ya no es un ajuste).
    inputMeter.setClipLampVisible (true);
    outputMeter.setClipLampVisible (true);

    // Fila Headroom: knob chico de la libreria (ASSettingKnob).
    settings.setCustomRow ("Headroom", &headroom);

    // Boton de ayuda dentro del modal: muestra que condimento es cada control.
    settings.addAndMakeVisible (helpButton);
    helpButton.onClick = [this] { showNameHelp(); };

    panel.getGearButton().onClick = [this] { settings.open(); };

    // ----- persistencia de las opciones de interfaz -----
    auto saveAndApply = [this] (const char* key, const juce::var& value)
    {
        processorRef.getUiState().setProperty (key, value, nullptr);
        applyUiSettings();
    };

    settings.theme.onChange         = [this, saveAndApply] { saveAndApply ("theme", settings.theme.getText()); };
    settings.windowSize.onChange    = [this, saveAndApply] { saveAndApply ("zoom", settings.windowSize.getSelectedItemIndex()); };

    // Modo de medicion de los vumetros: 0 = RMS (default), 1 = PEAK, 2 = RMS+PEAK.
    settings.meterMode.onChange = [this]
    {
        meterModeIndex = juce::jlimit (0, 2, settings.meterMode.getSelectedItemIndex());
        processorRef.getUiState().setProperty ("meterMode", meterModeIndex, nullptr);

        // Al cambiar de modo, el "max hold" del vumetro conservaba el pico
        // anterior y parecia que siempre media PEAK: se limpia todo.
        inputMeter.resetPeak();
        outputMeter.resetPeak();
    };

    // ----- attachments (unico punto donde los controles conocen su parametro) -----
    aMode        = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "mode",        mode);
    aDrive       = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "drive",       drive);
    aCharacter   = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "character",   character);
    aTone        = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "tone",        tone);
    aLowCut      = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "lowcut",      lowCut);
    aOutput      = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "output",      output);
    aMix         = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "mix",         mix);
    aGainComp    = std::make_unique<APVTS::ButtonAttachment>   (processorRef.apvts, "gaincomp",    gainComp);
    aPower       = std::make_unique<APVTS::ButtonAttachment>   (processorRef.apvts, "power",       pwr);
    aHeadroom    = std::make_unique<APVTS::SliderAttachment>   (processorRef.apvts, "headroom",    headroom);
    aOversamplingPanel = std::make_unique<APVTS::ComboBoxAttachment> (processorRef.apvts, "oversample", settings.oversampling);

    // ----- restaurar las opciones guardadas -----
    auto ui = processorRef.getUiState();
    const int themeIndex = ui.getProperty ("theme", "DEFAULT").toString().equalsIgnoreCase ("BLACK") ? 1 : 0;

    settings.theme.setSelectedItemIndex (themeIndex, juce::dontSendNotification);
    settings.windowSize.setSelectedItemIndex ((int) ui.getProperty ("zoom", 1), juce::dontSendNotification);
    meterModeIndex = juce::jlimit (0, 2, (int) ui.getProperty ("meterMode", 0));   // 0 = RMS (default)
    settings.meterMode.setSelectedItemIndex (meterModeIndex, juce::dontSendNotification);

    setSize (kEditorWidth, kEditorHeight);
    setResizable (false, false);

    applyUiSettings();

    // Estado inicial de PWR (el attachment ya lo cargo en el interruptor).
    if (auto* powerParam = processorRef.apvts.getRawParameterValue ("power"))
        lastPowered = powerParam->load() > 0.5f;

    applyPowerState (lastPowered);

    // Los vumetros se actualizan con un unico Timer a 60 Hz.
    startTimerHz (60);
}

ChimirriquiAudioProcessorEditor::~ChimirriquiAudioProcessorEditor()
{
    stopTimer();
    settings.setCustomRow ({}, nullptr);   // suelta el knob antes de destruirlo
    setLookAndFeel (nullptr);
}

//==============================================================================
void ChimirriquiAudioProcessorEditor::applyUiSettings()
{
    auto ui = processorRef.getUiState();

    lnf.setTheme (asaudio::Theme::byName (ui.getProperty ("theme", "DEFAULT").toString()), this);

    static const float zoom[] { 0.75f, 1.0f, 1.25f, 1.5f };
    const float z = zoom[juce::jlimit (0, 3, (int) ui.getProperty ("zoom", 1))];

    // El zoom se aplica al contenido (panel y ajustes), no al editor, para no pisar el factor de escala que
    // pueda poner el host. Es el mismo mecanismo que usan MidSideControl y Pegote.
    const auto scale = juce::AffineTransform::scale (z);
    panel.setTransform (scale);
    settings.setTransform (scale);
    setSize (juce::roundToInt ((float) kEditorWidth * z), juce::roundToInt ((float) kEditorHeight * z));
}

void ChimirriquiAudioProcessorEditor::lookAndFeelChanged()
{
    repaint();
}

// PWR abajo: efecto estandar de ASaudioUI. Controles (incluido LINK) semitransparentes y sin interaccion, vumetros
// apagados. Solo el PWR queda activo (hay que poder volver a encender).
void ChimirriquiAudioProcessorEditor::applyPowerState (bool on)
{
    asaudio::style::applyPowerState (on,
        { &mode, &drive, &character, &tone, &lowCut, &output, &mix, &gainComp },
        { &inputMeter, &outputMeter });
}

//==============================================================================
void ChimirriquiAudioProcessorEditor::place (juce::Component& component, int x, int y)
{
    panel.addAndMakeVisible (component);
    component.setTopLeftPosition (x, y);
}

void ChimirriquiAudioProcessorEditor::addFrame (juce::Rectangle<int> frameRect,
                                             const juce::String& plateText,
                                             bool brass)
{
    auto frame = std::make_unique<asaudio::ASGroupFrame> (
        plateText,
        brass ? asaudio::ASPlate::Variant::brass : asaudio::ASPlate::Variant::dark);

    panel.addAndMakeVisible (*frame);
    frame->setBounds (asaudio::ASGroupFrame::boundsForFrame (frameRect));
    frames.push_back (std::move (frame));
}

//==============================================================================
void ChimirriquiAudioProcessorEditor::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const auto dt  = lastMeterTime > 0.0
                       ? juce::jlimit (0.001, 0.2, now - lastMeterTime)
                       : 1.0 / 60.0;
    lastMeterTime = now;

    // PWR: se lee del parametro (el ButtonAttachment no avisa por onClick) y solo se aplica al cambiar.
    if (auto* powerParam = processorRef.apvts.getRawParameterValue ("power"))
    {
        const bool powered = powerParam->load() > 0.5f;

        if (powered != lastPowered)
        {
            lastPowered = powered;
            applyPowerState (powered);
        }
    }

    // Con GAIN COMP activo, OUTPUT sigue al SAL en sentido contrario:
    // si el SAL sube +3 dB, el OUTPUT baja 3 dB. El OUTPUT sigue libre:
    // moverlo no toca el SAL y el cambio se ve en el knob y en el numero.
    if (auto* driveParam = processorRef.apvts.getRawParameterValue ("drive"))
    {
        const auto driveDb = driveParam->load();

        if (! outputTrackingReady)
        {
            lastDriveDb = driveDb;
            outputTrackingReady = true;
        }
        else if (gainComp.getToggleState())
        {
            // La compensacion no es lineal: cada movimiento de SAL mueve
            // OUTPUT segun la diferencia de la curva (SAL -> OUTPUT).
            const auto outputDelta = gainCompOutputOffset (driveDb)
                                   - gainCompOutputOffset (lastDriveDb);

            if (std::abs (outputDelta) > 0.001f)
                nudgeOutput (outputDelta);
        }

        lastDriveDb = driveDb;
    }

    auto& p = processorRef;

    // Modo de medicion (Settings > METER):
    //   PEAK     -> barra y lampara con el pico real.
    //   RMS      -> barra y lampara con el RMS (la lampara sigue al nivel).
    //   RMS+PEAK -> barra con el RMS y lampara con el pico real.
    // Alimentacion estandar de ASaudioUI (la misma en todos los plugins): 0 RMS, 1 PEAK, 2 RMS+PEAK.
    const auto meterMode = static_cast<asaudio::MeterMode> (meterModeIndex);
    inputMeter.tick  (meterMode, p.inputLevels.read(),  (float) dt);
    outputMeter.tick (meterMode, p.outputLevels.read(), (float) dt);
}

void ChimirriquiAudioProcessorEditor::nudgeOutput (float deltaDb)
{
    auto* param = processorRef.apvts.getParameter ("output");

    if (param == nullptr)
        return;

    const auto& range = param->getNormalisableRange();
    const auto current = param->convertFrom0to1 (param->getValue());
    const auto next = juce::jlimit (range.start, range.end, current + deltaDb);

    if (std::abs (next - current) > 1.0e-4f)
        param->setValueNotifyingHost (param->convertTo0to1 (next));
}

void ChimirriquiAudioProcessorEditor::mouseDown (const juce::MouseEvent&)
{
    // Un clic en cualquier zona vacia apaga el resplandor de seleccion.
    juce::Component::unfocusAllComponents();
}

void ChimirriquiAudioProcessorEditor::mouseUp (const juce::MouseEvent& e)
{
    // Click en cualquiera de los dos vumetros (o sus hijos) -> resetear PICOS de AMBOS.
    const auto* src = e.originalComponent;

    if (src == &inputMeterHolder || src == &outputMeterHolder
        || inputMeterHolder.isParentOf (src) || outputMeterHolder.isParentOf (src))
    {
        inputMeter.resetPeak();
        outputMeter.resetPeak();
    }
    juce::Component::mouseUp (e);
}

//==============================================================================
void ChimirriquiAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (lnf.getTheme().panelB);
}

void ChimirriquiAudioProcessorEditor::resized()
{
    panel.setBounds (0, 0, kEditorWidth, kEditorHeight);
    settings.setBounds (0, 0, kEditorWidth, kEditorHeight);
    layoutHelpButton();
}

void ChimirriquiAudioProcessorEditor::layoutHelpButton()
{
    // Misma geometria que ASSettingsPanel::resized(): modal de 480 px centrado,
    // filas de 40 px y boton Close abajo a la derecha.
    constexpr int rowH = 40;
    constexpr int top  = 30;

    const auto mask = settings.getVisibleRows();
    int rows = 0;

    for (int i = 0; i < 9; ++i)
        if ((mask & (1 << i)) != 0)
            ++rows;

    const int h = top + rows * rowH + 16 + 36 + 20;
    const auto modal = juce::Rectangle<int> (0, 0, 480, h)
                         .withCentre ({ settings.getWidth() / 2,
                                        juce::jmin (110 + h / 2, settings.getHeight() / 2 + 20) });
    const auto inner = modal.reduced (26, 0).withTrimmedTop (top);

    // A la izquierda del boton Close.
    helpButton.setBounds (inner.getRight() - 100 - 110,
                          inner.getY() + rows * rowH + 16, 100, 36);
}

void ChimirriquiAudioProcessorEditor::showNameHelp()
{
    const juce::String text =
        "CONTROLES:\n"
        "Sal = Drive\n"
        "Laurel = Character\n"
        "Aceite/Vinagre = Tone\n"
        "Filtro = Low Cut (HPF)\n"
        "Chimi = Mix (Dry / Wet)\n"
        "LINK = Gain Compensation\n"
        "Headroom = Saturation Threshold";

    // El aviso cuelga de los ajustes (que tienen el zoom aplicado), asi se ve del mismo tamano que el resto.
    juce::CallOutBox::launchAsynchronously (makeHelpContent (text),
                                            helpButton.getScreenBounds(),
                                            &settings);
}

std::unique_ptr<juce::Component> ChimirriquiAudioProcessorEditor::makeHelpContent (const juce::String& text)
{
    auto label = std::make_unique<juce::Label>();
    label->setText (text, juce::dontSendNotification);
    label->setJustificationType (juce::Justification::centredLeft);
    label->setColour (juce::Label::textColourId, lnf.getTheme().ink);
    label->setColour (juce::Label::backgroundColourId, lnf.getTheme().panelB);
    // Tamano a medida del texto: ancho = linea mas larga, alto = cantidad de lineas. El texto va centrado
    // en vertical, asi que el margen de arriba y el de abajo son iguales y no quedan espacios vacios.
    const auto font = label->getFont();
    const auto lines = juce::StringArray::fromLines (text);

    float textWidth = 0.0f;
    for (const auto& line : lines)
    {
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (font, line, 0.0f, 0.0f);
        textWidth = juce::jmax (textWidth, glyphs.getBoundingBox (0, -1, true).getWidth());
    }

    constexpr int marginX = 16, marginY = 14;
    label->setBorderSize ({ marginY, marginX, marginY, marginX });
    label->setSize ((int) std::ceil (textWidth) + 2 * marginX + 6,
                    (int) std::ceil ((float) lines.size() * font.getHeight()) + 2 * marginY + 2);
    return label;
}
