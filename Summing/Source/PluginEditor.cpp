#include "PluginEditor.h"

#include "PluginProcessor.h"

#include <BinaryData.h>

#include <array>
#include <cmath>

//==============================================================================
namespace
{
    constexpr int margin = 8;

    // MIX layout (dos columnas compactas, ancho total 688 x alto 522)
    //   Columna izquierda : MODE + OUTPUT (apilados)
    //   Columna derecha   : METER a todo el alto (vumetros IN/OUT + LINK y PWR debajo)
    constexpr int mixModeFrameWidth = 424;  // columna controles
    constexpr int mixMetersFrameWidth = 240;  // columna medidores
    constexpr int mixTotalWidth = margin + mixModeFrameWidth + margin + mixMetersFrameWidth + margin; // 688

    // BUS layout (una columna, ancho 440 x alto 536)
    // Margen lateral de 34 px para dejar completamente libres los 4 tornillos de las esquinas (x=14..30 y x=410..426)
    constexpr int busMarginX = 34;
    constexpr int busFrameW = 372; // 440 - 2*34 = 372

    // Areas utiles verticales. contentTop = 74 como en Pegote: la placa (20 px) queda en
    // y = 62..82, justo debajo del borde del encabezado (que termina en 58). Los marcos
    // terminan 36 px antes del borde inferior de la ventana (igual que Pegote), para que
    // los tornillos inferiores (y = alto-30..alto-14) queden por fuera de los cuadros.
    constexpr int contentTop = 74;   // linea superior de los marcos, bajo el encabezado
    constexpr int contentBottomMix = 486; // linea inferior de los marcos en MIX (alto 522)
    constexpr int contentBottomBus = 500; // linea inferior del marco METER en BUS (alto 536)
    constexpr int modeHeight = 84;
    constexpr int modeGap = 12;
    constexpr int gainTop = contentTop + modeHeight + modeGap; // 170
    constexpr int plateOverhang = asaudio::ASGroupFrame::plateOverhang; // 12

    // Marco METER de MIX: vumetros arriba y, debajo, los switches LINK (bajo IN) y
    // PWR (bajo OUT). El medidor se estira para llenar lo que queda del marco
    // (ASLedMeter admite setSize): 412 - 14 - 8 - 71 - 8 = 311 px, su alto de fabrica.
    constexpr int mixMeterTopPad = 14;    // aire entre la linea superior del marco y los vumetros
    constexpr int mixMeterBottomPad = 8;  // aire entre los switches y la linea inferior del marco
    constexpr int mixSwitchGap = 8;       // separacion entre el vumetro y los switches
    constexpr int mixSwitchHeight = 71;   // ASToggleSwitch vertical (ranura + rotulo)

    // Alto de la placa ASPlate. La biblioteca no expone una constante publica:
    // ASPlate fija su alto en 20 px (setSize (widthForText (t), 20) en ASPanels.cpp)
    // y ASGroupFrame dibuja la placa con 20 px.
    constexpr int plateHeight = 20;

    // Selector MODE. Orden VISUAL: MIX, BUS A, BUS B, BUS C, BUS D.
    // Indices del procesador (mode_selector del APVTS): 0=A, 1=B, 2=C, 3=D, 4=MIX.
    // Se mantienen los indices del procesador para no romper presets ni el DSP.
    constexpr int editorToProcMode[5] = { 4, 0, 1, 2, 3 };
    constexpr int procToEditorMode[5] = { 1, 2, 3, 4, 0 };

    constexpr int editorModeIndex(int editorIndex) noexcept
    {
        return (editorIndex >= 0 && editorIndex < 5) ? editorToProcMode[editorIndex] : 0;
    }

    constexpr int procModeIndex(int processorIndex) noexcept
    {
        return (processorIndex >= 0 && processorIndex < 5) ? procToEditorMode[processorIndex] : 0;
    }

    // Alto real del medidor ASLedMeter: fila superior (24) + separacion (6) +
    // rack de LEDs (256) + separacion (5) + label (20) = 311 px.
    constexpr int meterHeight = 24 + 6 + asaudio::ASLedMeter::rackHeight + 5 + 20;

    /** Dueno de las tipografias oficiales de ASaudioUI.

        asaudio::Fonts guarda las tres typefaces en variables de archivo (gMedium,
        gSemi, gBrand), que el sistema destruye al terminar el proceso, cuando JUCE
        ya esta apagado: en macOS eso lanza una excepcion (REAPER "se cerro
        inesperadamente" al salir) y en Windows puede dejar el host colgado en
        segundo plano.

        Por eso este objeto hereda de DeletedAtShutdown: JUCE lo destruye en
        shutdownJuce_GUI (al eliminarse la ultima instancia), mientras el
        sistema de fuentes sigue vivo, y ahi se sueltan las typefaces. Si luego se
        vuelve a crear un editor, se registran de nuevo.

        Se crea en el hilo de mensajes (el constructor del editor), antes de crear
        o pintar cualquier componente.
    */
    class FontsOwner final : public juce::DeletedAtShutdown
    {
    public:
        static void ensureRegistered()
        {
            if (instance == nullptr)
                instance = new FontsOwner();
        }

        ~FontsOwner() override
        {
            // Suelta las referencias de asaudio::Fonts (usan fuentes del sistema).
            asaudio::Fonts::setTypefaces({}, {}, {});
            instance = nullptr;
        }

    private:
        FontsOwner()
        {
            auto medium = juce::Typeface::createSystemTypefaceFor(BinaryData::BarlowCondensedMedium_ttf,
                (size_t)BinaryData::BarlowCondensedMedium_ttfSize);
            auto semiBold = juce::Typeface::createSystemTypefaceFor(BinaryData::BarlowCondensedSemiBold_ttf,
                (size_t)BinaryData::BarlowCondensedSemiBold_ttfSize);
            auto brand = juce::Typeface::createSystemTypefaceFor(BinaryData::BodoniModaItalicSemiBold_ttf,
                (size_t)BinaryData::BodoniModaItalicSemiBold_ttfSize);
            asaudio::Fonts::setTypefaces(medium, semiBold, brand);

#if JUCE_MAC
            // macOS: ~CachingWrapper (destructor de la typeface creada desde memoria)
            // lanza una excepcion al liberarse. Hasta saber por que, se guarda una
            // referencia extra que nunca se libera, para que la fuente no se destruya
            // jamas (el sistema recupera la memoria al terminar el proceso).
            [[maybe_unused]] auto* const keepFontsAlive
                = new std::array<juce::Typeface::Ptr, 3>{ medium, semiBold, brand };
#endif
        }

        static inline FontsOwner* instance = nullptr;
    };

    void ensureAsaudioFontsRegistered()
    {
        FontsOwner::ensureRegistered();
    }
}

//==============================================================================
SummingAudioProcessorEditor::FontsBootstrap::FontsBootstrap()
{
    ensureAsaudioFontsRegistered();
}

//==============================================================================
SummingAudioProcessorEditor::SummingAudioProcessorEditor(SummingAudioProcessor& processorToUse)
    : AudioProcessorEditor(&processorToUse),
    processor(processorToUse)
{
    // Las tipografias oficiales ya estan registradas: las registra fontsBootstrap
    // (miembro declarado antes que el resto, se construye primero).

    setLookAndFeel(&lookAndFeel);
    setOpaque(true);

    // Tema persistido (DEFAULT / BLACK). setTheme repinta el arbol si recibe la raiz.
    applyThemeIndex(processor.lastThemeIdx);

    //--- Contenedor logico ---------------------------------------------------
    content.setOpaque(false);
    addAndMakeVisible(content);

    //--- Panel ASaudioUI (primero, para quedar por detras de todo) -----------
    // Dibuja el fondo (degrade + textura), los 4 tornillos y el encabezado con
    // la marca "ASaudio", el nombre del plugin y el GearButton.
    panel.setPluginName("Summing");
    content.addAndMakeVisible(panel);

    // El GearButton no debe quedarse con el anillo de foco al hacer clic en el
    // fondo: ni al pulsarlo directamente ni por el "default component" del
    // panel (JUCE enfoca ese componente antes de entregar el clic).
    panel.getGearButton().setMouseClickGrabsKeyboardFocus(false);

    // Zonas no interactivas: el editor las escucha para retirar el foco de
    // teclado en cada clic sobre el fondo, marcos o medidores.
    panel.setMouseClickGrabsKeyboardFocus(false);
    content.setMouseClickGrabsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);

    for (auto* zone : { static_cast<juce::Component*> (&panel),
                        static_cast<juce::Component*> (&content),
                        static_cast<juce::Component*> (&modeFrame),
                        static_cast<juce::Component*> (&gainFrame),
                        static_cast<juce::Component*> (&metersFrame) })
    {
        // Ninguna de estas zonas toma foco al hacer clic: asi JUCE no salta al
        // "default component" (el GearButton) al pulsar sobre el fondo.
        zone->setMouseClickGrabsKeyboardFocus(false);
        zone->addMouseListener(this, false);
    }

    //--- Marcos y placas ------------------------------------------------------
    modeFrame.setPlate("MODE", asaudio::ASPlate::Variant::brass);
    gainFrame.setPlate("OUTPUT", asaudio::ASPlate::Variant::brass);
    metersFrame.setPlate("METER", asaudio::ASPlate::Variant::brass);

    content.addAndMakeVisible(modeFrame);
    content.addAndMakeVisible(gainFrame);
    content.addAndMakeVisible(metersFrame);

    //--- MODE ----------------------------------------------------------------
    // Orden visual: MIX - BUS A - BUS B - BUS C - BUS D
    // (mapeo a los indices del procesador en procModeIndex/editorModeIndex).
    modeSelector.setItems({ "MIX BUS", "BUS A", "BUS B", "BUS C", "BUS D" },
        procModeIndex(processor.getModeIndex()));
    modeSelector.onChange = [this]
        {
            processor.requestBusChange(editorModeIndex(modeSelector.getSelectedItemIndex()));
        };
    content.addAndMakeVisible(modeSelector);

    //--- PWR: encendido global (bajo el vumetro OUT, marco METER) ------------
    // El interruptor no ejecuta el bypass por su cuenta: mueve el parametro
    // global_power y el DSP hace el fundido de 20 ms con latencia constante.
    // Palanca ARRIBA (true) = encendido; palanca ABAJO (false) = bypass.
    content.addAndMakeVisible(pwrSwitch);

    //--- OUTPUT: dos perillas LOCALES (solo MIX) -----------------------------
    for (auto* knob : { &inputKnob, &outputKnob })
    {
        knob->setBipolar(true);
        knob->setDoubleClickReturnValue(true, 0.0);
        content.addAndMakeVisible(*knob);
    }

    // Los attachments se crean DESPUES de los componentes (se destruyen antes).
    inputAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.apvts, "input_trim", inputKnob);
    // OUTPUT no usa SliderAttachment: el knob muestra la ganancia de salida
    // efectiva (parametro - INPUT con GAIN COMP) y se mueve solo al tocar INPUT.
    outputBinding = std::make_unique<OutputGainBinding>(
        processor.apvts, outputKnob,
        [this] { return processor.gainCompensation.load(std::memory_order_relaxed); });

    // INPUT avisa antes de publicar su parametro: OUTPUT se actualiza al instante.
    inputKnob.onValueWillChange = [this](double newInputDb)
        {
            if (outputBinding != nullptr)
                outputBinding->refresh(newInputDb);
        };

    // El formateo del valor se fija DESPUES de los attachments: SliderAttachment
    // sobrescribe textFromValueFunction y valueFromTextFunction con el texto del
    // parametro (ver juce_ParameterAttachments.cpp), asi que asignarlos antes no
    // servia de nada. Aqui se usa summing::dbText: 1 decimal, 2 como maximo.
    for (auto* knob : { &inputKnob, &outputKnob })
    {
        knob->textFromValueFunction = [](double v) { return summing::dbText(v) + " dB"; };
        knob->valueFromTextFunction = [](const juce::String& s) { return asaudio::text::dbFromText(s); };
        knob->rawTextFromValue = [](double v) { return summing::dbText(v); };

        // El attachment ya mostro el texto con el formateo de JUCE (7 decimales):
        // se refresca el campo de valor con el nuevo formateo.
        knob->valueChanged();
    }

    // El attachment se destruye antes que el componente (declarado despues).
    pwrAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        processor.apvts, "global_power", pwrSwitch);

    // PWR atenua y bloquea INPUT/OUTPUT mientras el plugin esta apagado.
    // ASToggleSwitch no avisa por onClick y el ButtonAttachment no notifica, asi
    // que el estado se refresca desde el timer (lastPowerState).
    lastPowerState = pwrSwitch.getToggleState();
    updatePowerDependentControls(lastPowerState);

    //--- LINK (bajo el vumetro IN, marco METER) ------------------------------
    // Palanca ARRIBA = activo. El estado vive en el processor (persistido en
    // UI_STATE) y la compensacion INPUT -> OUTPUT la hace el DSP: el editor solo
    // conmuta el flag. No hay attachment: no es un parametro del APVTS.
    gainCompSwitch.setToggleState(processor.gainCompensation, juce::dontSendNotification);
    gainCompSwitch.onClick = [this]
        {
            processor.gainCompensation = gainCompSwitch.getToggleState();

            // El knob OUTPUT pasa a mostrar (o dejar de mostrar) la compensacion.
            if (outputBinding != nullptr)
                outputBinding->refresh();
        };
    content.addAndMakeVisible(gainCompSwitch);

    //--- METER: dos LedMeter (entrada y salida) ------------------------------
    // La lampara de clip esta siempre activa (valor por defecto de ASLedMeter).
    content.addAndMakeVisible(inputMeter);
    content.addAndMakeVisible(outputMeter);

    // Reset de picos: el clic en el numero o la lampara de un medidor resetea tambien
    // al otro (callback de la libreria, igual que en Pegote). Los medidores no toman
    // foco de teclado (evita el anillo del GearButton al hacer clic).
    inputMeter.setMouseClickGrabsKeyboardFocus(false);
    outputMeter.setMouseClickGrabsKeyboardFocus(false);
    inputMeter.onPeakReset = [this] { outputMeter.resetPeak(); };
    outputMeter.onPeakReset = [this] { inputMeter.resetPeak(); };

    // Picos retenidos mientras la interfaz estaba cerrada: se descartan para que
    // el medidor arranque limpio en lugar de mostrar un maximo viejo al abrir.
    processor.resetVuPeakLatches();

    //--- Settings ------------------------------------------------------------
    panel.getGearButton().onClick = [this] { settingsPanel.open(); };

    settingsPanel.windowSize.onChange = [this]
        {
            const auto idx = settingsPanel.windowSize.getSelectedItemIndex();
            static constexpr float scales[]{ 0.75f, 1.0f, 1.25f, 1.5f };
            const auto scale = scales[juce::jlimit(0, 3, idx)];

            processor.lastWindowScale = scale;
            setInterfaceScale(scale);
        };

    settingsPanel.theme.onChange = [this]
        {
            const auto idx = settingsPanel.theme.getSelectedItemIndex();

            // Compartido: cambia el tema en todas las instancias (GlobalParameterManager).
            processor.setThemeShared(idx);
            applyThemeIndex(processor.lastThemeIdx);
            settingsPanel.theme.setSelectedItemIndex(processor.lastThemeIdx, juce::dontSendNotification);
        };

    settingsPanel.oversampling.onChange = [this]
        {
            const auto idx = settingsPanel.oversampling.getSelectedItemIndex();

            // Reconstruye el oversampler de las cinco cadenas y reajusta la latencia.
            // Corre en el hilo de mensajes; el processor protege el cambio con
            // suspendProcessing + SpinLock/try-lock. La variante "Shared" ademas
            // propaga el ajuste al resto de instancias.
            processor.setOversamplingModeShared(idx);

            // Refrescar el selector con el valor realmente aplicado (el processor
            // acota el indice a 0..3).
            settingsPanel.oversampling.setSelectedItemIndex(processor.lastOversamplingIdx, juce::dontSendNotification);
        };

    // Modo de los medidores LED (0 = RMS, 1 = PEAK, 2 = RMS+PEAK).
    settingsPanel.meterMode.onChange = [this]
        {
            const auto index = settingsPanel.meterMode.getSelectedItemIndex();

            processor.setMeterModeShared(index);
            settingsPanel.meterMode.setSelectedItemIndex(processor.meterMode, juce::dontSendNotification);
            inputMeter.resetPeak();
            outputMeter.resetPeak();
        };

    // Piso de ruido (checkbox "Noise floor"): compartido con todas las instancias.
    // Apagarlo o encenderlo desde cualquier bus o desde el Mix lo cambia en todas.
    noiseFloorCheckbox.onClick = [this]
        {
            processor.setNoiseFloorEnabledShared(noiseFloorCheckbox.getToggleState());
        };

    // Panel de ajustes: ASSettingsPanel de la libreria (el mismo que usan los demas
    // plugins ASaudio). Oversampling: Off / 2x / 4x / 8x (los items de fabrica son 1x..8x).
    settingsPanel.oversampling.clear(juce::dontSendNotification);
    settingsPanel.oversampling.addItemList({ "Off", "2x", "4x", "8x" }, 1);

    // Filas extra propias de Summing: Noise floor (checkbox) y Bus link (informativa).
    busLinkIndicator.setShowCaption(false);
    busLinkIndicator.setSize(busLinkIndicator.getPreferredWidth(), 22);
    settingsPanel.setCustomRow("Noise floor", &noiseFloorCheckbox, true);
    settingsPanel.setCustomRow2("Bus link", &busLinkIndicator, true);
    settingsPanel.setVisibleRows(asaudio::ASSettingsPanel::windowSizeRow
                               | asaudio::ASSettingsPanel::themeRow
                               | asaudio::ASSettingsPanel::oversamplingRow
                               | asaudio::ASSettingsPanel::customRow
                               | asaudio::ASSettingsPanel::meterModeRow
                               | asaudio::ASSettingsPanel::customRow2);

    // addChildComponent mantiene el panel OCULTO hasta que el usuario haga
    // click en la ruedita dentada del encabezado (settingsPanel.open()).
    addChildComponent(settingsPanel);

    // U2: el TooltipWindow se crea al principio y queda por detras del modal,
    // asi que sus tooltips no se veian con Settings abierto. Al frente y sin
    // robar el foco, para que sigan apareciendo sobre el panel de ajustes.
    tooltipWindow.toFront(false);

    // El panel se construyo sin padre: sus labels leyeron el LookAndFeel por
    // defecto. Se refresca ahora que hereda el tema del editor.
    settingsPanel.lookAndFeelChanged();

    // Estado inicial del panel de ajustes.
    settingsPanel.windowSize.setSelectedItemIndex(processor.lastWindowScale <= 0.8f ? 0
        : processor.lastWindowScale <= 1.1f ? 1
        : processor.lastWindowScale <= 1.3f ? 2 : 3, juce::dontSendNotification);
    settingsPanel.theme.setSelectedItemIndex(processor.lastThemeIdx, juce::dontSendNotification);
    settingsPanel.oversampling.setSelectedItemIndex(processor.lastOversamplingIdx, juce::dontSendNotification);
    settingsPanel.meterMode.setSelectedItemIndex(processor.meterMode, juce::dontSendNotification);
    noiseFloorCheckbox.setToggleState(processor.noiseFloorEnabled, juce::dontSendNotification);

    //--- Registrar listener de buses activos ---------------------------------
    summing::GlobalParameterManager::getInstance().addListener(processor.getBusId(), this);
    lastRegisteredBus = static_cast<int> (processor.getBusId());

    // Estado de enlace inicial: se muestra en la fila "Bus link" de Settings.
    busLinkIndicator.setMask(summing::BusRegistry::getInstance().getActiveMask());

    //--- Modo actual ---------------------------------------------------------
    currentMode = processor.getModeIndex();
    lastMode = currentMode;
    modeSelector.setSelectedItemIndex(procModeIndex(currentMode), juce::dontSendNotification);

    setResizable(false, false);
    setInterfaceScale(processor.lastWindowScale <= 0.0f ? 1.0f : processor.lastWindowScale);

    startTimerHz(60);   // 60 Hz: medidores mas reactivos. Mantener igual a "dt" en timerCallback().
}

SummingAudioProcessorEditor::~SummingAudioProcessorEditor()
{
    summing::GlobalParameterManager::getInstance().removeListener(this);
    stopTimer();
    setLookAndFeel(nullptr);
}

//==============================================================================
void SummingAudioProcessorEditor::setInterfaceScale(float newScale)
{
    interfaceScale = juce::jlimit(0.75f, 1.5f, newScale);

    content.setTransform(juce::AffineTransform::scale(interfaceScale));

    const int w = getBaseWidth();
    const int h = getBaseHeight();
    setSize(juce::roundToInt(w * interfaceScale),
        juce::roundToInt(h * interfaceScale));
}

//==============================================================================
void SummingAudioProcessorEditor::paint(juce::Graphics& graphics)
{
    // El fondo, la textura, los tornillos y el encabezado los dibuja ASPanel.
    // Aqui solo se cubre el area que queda fuera de 'content' cuando la escala
    // de ventana es menor que el 100 %.
    graphics.fillAll(lookAndFeel.getTheme().panelB);
}

//==============================================================================
void SummingAudioProcessorEditor::resized()
{
    // El contenido mantiene siempre el tamano logico; la transformacion lo
    // escala sin tocar el layout.
    const int w = getBaseWidth();
    const int h = getBaseHeight();
    content.setBounds(0, 0, w, h);

    // Panel ASaudioUI: ocupa el editor completo y queda por detras de todo.
    panel.setBounds(0, 0, w, h);

    layoutContent();

    // El panel de ajustes cubre el editor completo y se escala igual.
    settingsPanel.setBounds(0, 0, w, h);
    settingsPanel.setTransform(juce::AffineTransform::scale(interfaceScale));

    // ASPanel::resized() ya coloca el GearButton (22 px, mismo lugar y tamano que
    // en los demas plugins ASaudio): no se pisa su posicion.
}

//==============================================================================
void SummingAudioProcessorEditor::layoutContent()
{
    if (currentMode == 4) // MIX
        layoutMix();
    else
        layoutBus();
}

//==============================================================================
void SummingAudioProcessorEditor::globalParameterChanged(summing::GlobalParamId parameter, float value)
{
    // Se llama desde el timer de GlobalParameterManager (hilo de mensajes) para
    // los ajustes compartidos de otra instancia. El procesador ya aplico el
    // cambio; aqui se refresca la UI para que el panel de ajustes muestre el
    // valor vigente sin reenviar notificaciones (dontSendNotification).
    switch (parameter)
    {
    case summing::GlobalParamId::oversampling:
        settingsPanel.oversampling.setSelectedItemIndex(static_cast<int> (std::lround(value)), juce::dontSendNotification);
        break;

    case summing::GlobalParamId::meterMode:
        settingsPanel.meterMode.setSelectedItemIndex(juce::jlimit(0, 2, static_cast<int> (std::lround(value))), juce::dontSendNotification);
        inputMeter.resetPeak();
        outputMeter.resetPeak();
        break;

    case summing::GlobalParamId::theme:
        applyThemeIndex(juce::jlimit(0, 1, static_cast<int> (std::lround(value))));
        settingsPanel.theme.setSelectedItemIndex(processor.lastThemeIdx, juce::dontSendNotification);
        break;

    case summing::GlobalParamId::noiseFloor:
        noiseFloorCheckbox.setToggleState(value >= 0.5f, juce::dontSendNotification);
        break;

    default:
        break;
    }
}

void SummingAudioProcessorEditor::activeBusesChanged(std::uint32_t mask)
{
    // Se llama desde el timer de GlobalParameterManager (hilo de mensajes).
    // El estado de enlace se muestra en el panel de ajustes ("Bus link").
    busLinkIndicator.setMask(mask);
}

//==============================================================================
// MIX: layout de dos columnas compactas (ancho 688 x alto 522)
void SummingAudioProcessorEditor::layoutMix()
{
    // Columna izquierda (apilada): MODE y OUTPUT hasta el borde inferior.
    // Columna derecha: METER a todo el alto (vumetros + LINK y PWR debajo).
    //   MODE  : y =  62 .. 158
    //   OUTPUT: y = 158 .. 486   (contenido 170 .. 486)
    //   METER : y =  62 .. 486   (contenido  74 .. 486)
    const int gainHeight = contentBottomMix - gainTop;
    const int levelHeight = contentBottomMix - contentTop;

    // Alto del vumetro: lo que queda del marco METER sobre los switches.
    const int meterH = levelHeight - mixMeterTopPad - mixSwitchGap - mixSwitchHeight - mixMeterBottomPad;

    const int rightColX = margin + mixModeFrameWidth + margin;

    // Marcos (incluyen 12 px de placa por encima)
    modeFrame.setBounds(margin, contentTop - plateOverhang, mixModeFrameWidth, modeHeight + plateOverhang);
    gainFrame.setBounds(margin, gainTop - plateOverhang, mixModeFrameWidth, gainHeight + plateOverhang);
    metersFrame.setBounds(rightColX, contentTop - plateOverhang, mixMetersFrameWidth, levelHeight + plateOverhang);

    gainFrame.setVisible(true);
    metersFrame.setVisible(true);

    // Contenido del marco MODE (centrado vertical en sus 84 px).
    constexpr int selectorHeight = 30;
    constexpr int selectorPad = 24;
    const int modeCenterY = contentTop + (modeHeight - selectorHeight) / 2;

    // El selector ocupa todo el ancho del marco, con 24 px de aire a cada lado.
    modeSelector.setBounds(margin + selectorPad, modeCenterY, mixModeFrameWidth - 2 * selectorPad, selectorHeight);

    // LINK y PWR: debajo de los vumetros, dentro del marco METER. El par queda centrado
    // horizontalmente en el marco (mismo eje que el par de vumetros).
    {
        constexpr int swMeterWidth = asaudio::ASLedMeter::moduleWidth;
        constexpr int swMeterGap = 24;   // igual que meterGap de mas abajo

        const int swX = rightColX + (mixMetersFrameWidth - (2 * swMeterWidth + swMeterGap)) / 2;
        const int swY = contentTop + mixMeterTopPad + meterH + mixSwitchGap;

        gainCompSwitch.setBounds(swX, swY, swMeterWidth, mixSwitchHeight);
        gainCompSwitch.setVisible(true);

        pwrSwitch.setBounds(swX + swMeterWidth + swMeterGap, swY, swMeterWidth, mixSwitchHeight);
        pwrSwitch.setVisible(true);
    }

    // Dos celdas (INPUT y OUTPUT) centradas en el marco. El dial de ASKnob mide
    // 96 px fijos; cellGap es la separacion entre las dos celdas (se puede
    // abrir o cerrar a gusto).
    constexpr int cellWidth = 120;
    constexpr int cellHeight = 148;
    constexpr int cellGap = 80;
    constexpr int cellsTotal = 2 * cellWidth + cellGap;
    const int cellsX = margin + (mixModeFrameWidth - cellsTotal) / 2;
    const int cellsY = gainTop + (gainHeight - cellHeight) / 2;

    inputKnob.setBounds(cellsX, cellsY, cellWidth, cellHeight);
    outputKnob.setBounds(cellsX + cellWidth + cellGap, cellsY, cellWidth, cellHeight);

    inputKnob.setVisible(true);
    outputKnob.setVisible(true);

    // Dos LedMeter de 84 x 311 en el marco METER, pegados arriba (los switches van debajo).
    constexpr int meterWidth = asaudio::ASLedMeter::moduleWidth;
    constexpr int meterGap = 24;

    constexpr int metersTotal = 2 * meterWidth + meterGap; // 192
    const int metersX = rightColX + (mixMetersFrameWidth - metersTotal) / 2;
    const int metersY = contentTop + mixMeterTopPad;

    inputMeter.setBounds(metersX, metersY, meterWidth, meterH);
    outputMeter.setBounds(metersX + meterWidth + meterGap, metersY, meterWidth, meterH);
}

//==============================================================================
// BUS A-D: layout de una columna estrecha (ancho 440 x alto 536)
void SummingAudioProcessorEditor::layoutBus()
{
    // Margen lateral de 34 px para no tocar los tornillos izquierdo/derecho (x=14..30 y x=410..426)
    const int frameX = busMarginX; // 34
    const int frameW = busFrameW;   // 372 (va de x=34 a x=406)

    const int levelHeight = contentBottomBus - gainTop; // 500 - 170 = 330

    // MODE frame ocupa la parte superior
    modeFrame.setBounds(frameX, contentTop - plateOverhang, frameW, modeHeight + plateOverhang);
    modeFrame.setVisible(true);

    // Marco METER ocupa el resto vertical
    // y = 158..500 (alto 342 con overhang de 12px = 354px)
    // La linea inferior del marco queda en y = 500, 6 px por encima de los tornillos (y = 506..522).
    metersFrame.setBounds(frameX, gainTop - plateOverhang, frameW, levelHeight + plateOverhang);
    metersFrame.setVisible(true);

    // OUTPUT oculto en BUS
    gainFrame.setVisible(false);

    // Contenido del marco MODE (centrado vertical en sus 84 px).
    constexpr int selectorHeight = 30;
    const int modeCenterY = contentTop + (modeHeight - selectorHeight) / 2;
    modeSelector.setBounds(frameX + 16, modeCenterY, frameW - 32, selectorHeight);

    // PWR y GAIN COMP no reservan espacio en BUS.
    pwrSwitch.setVisible(false);
    gainCompSwitch.setVisible(false);

    // Knobs ocultos en BUS
    inputKnob.setVisible(false);
    outputKnob.setVisible(false);

    // Dos LedMeter de 84 x 311 centrados horizontalmente en el marco LEVEL.
    constexpr int meterWidth = asaudio::ASLedMeter::moduleWidth;  // 84
    constexpr int meterGap = 28; // gap adecuado

    constexpr int metersTotal = 2 * meterWidth + meterGap; // 196
    const int metersX = frameX + (frameW - metersTotal) / 2; // 34 + (372 - 196) / 2 = 122
    // Area util del marco LEVEL: y = 158 hasta 488 (330px alto)
    // Medidor 311px centrado = 167..478 (margenes 9px sup y 10px inf)
    const int metersY = gainTop + (levelHeight - meterHeight) / 2; // 158 + (330-311)/2 = 167

    inputMeter.setBounds(metersX, metersY, meterWidth, meterHeight);
    outputMeter.setBounds(metersX + meterWidth + meterGap, metersY, meterWidth, meterHeight);
}

//==============================================================================
void SummingAudioProcessorEditor::updatePowerDependentControls(bool isPowered)
{
    // H21: isPowered true = palanca ARRIBA (PWR encendido). isPowered false = palanca
    // ABAJO (bypass): perillas, LINK y selector MODE atenuados y sin interaccion, y
    // vumetros apagados. Solo el PWR queda activo. Es el efecto estandar de ASaudioUI,
    // el mismo en todos los plugins (asaudio::style::applyPowerState).
    asaudio::style::applyPowerState(isPowered,
        { &inputKnob, &outputKnob, &gainCompSwitch, &modeSelector },
        { &inputMeter, &outputMeter });
}

//==============================================================================
void SummingAudioProcessorEditor::mouseDown(const juce::MouseEvent&)
{
    // Clic sobre fondo o marcos: JUCE enfoco antes el componente por
    // defecto del panel (el GearButton), que se quedaba con el anillo ambar.
    // Se retira el foco para que el clic "para deseleccionar" no marque nada.
    // (El reset de picos de los medidores lo hace onPeakReset de la libreria.)
    if (isShowing())
        giveAwayKeyboardFocus();
}

//==============================================================================
void SummingAudioProcessorEditor::applyThemeIndex(int themeIndex)
{
    const auto index = juce::jlimit(0, 1, themeIndex);

    processor.lastThemeIdx = index;

    lookAndFeel.setTheme(index == 0 ? asaudio::Theme::defaultTheme()
        : asaudio::Theme::blackTheme(),
        this);

    settingsPanel.lookAndFeelChanged();
}

//==============================================================================
void SummingAudioProcessorEditor::timerCallback()
{
    // GAIN COMP: mantiene el knob OUTPUT al dia con INPUT (automatizacion del
    // host, cambio de estado, etc.).
    if (outputBinding != nullptr)
        outputBinding->refresh();

    // Modo: se sincroniza desde el procesador. setSelectedItemIndex() no dispara
    // onChange, asi que no se realimenta el bucle.
    const auto mode = processor.getModeIndex();

    if (mode != lastMode)
    {
        lastMode = mode;
        currentMode = mode;

        // Mapeo inverso: proc 4(MIX)->0, 0(A)->1, 1(B)->2, 2(C)->3, 3(D)->4
        modeSelector.setSelectedItemIndex(procModeIndex(mode), juce::dontSendNotification);

        // Cambio de layout: reconstruir bounds y redimensionar ventana.
        setInterfaceScale(interfaceScale); // Reaplica tamano con nuevas dimensiones base.
    }

    // Bus de registro: el editor debe figurar en el bus que el procesador tiene
    // activo. currentBus lo actualiza el timer del procesador (10 Hz), por eso se
    // compara contra el bus real y no contra el indice de modo, que cambia antes.
    // addListener() ignora duplicados y removeListener() solo descuenta esta
    // entrada, de modo que el par remove/add no altera el estado de los demas.
    const auto registeredBus = static_cast<int> (processor.getBusId());

    if (registeredBus != lastRegisteredBus)
    {
        auto& manager = summing::GlobalParameterManager::getInstance();
        manager.removeListener(this);
        manager.addListener(processor.getBusId(), this);
        lastRegisteredBus = registeredBus;

        busLinkIndicator.setMask(summing::BusRegistry::getInstance().getActiveMask());
    }

    // PWR: se sincroniza desde el parametro global. ASToggleSwitch no dispara
    // onClick y el ButtonAttachment no notifica, asi que el estado visual y la
    // atenuacion de las perillas se refrescan aqui.
    const bool powered = processor.apvts.getRawParameterValue("global_power")->load() > 0.5f;

    if (powered != pwrSwitch.getToggleState())
        pwrSwitch.setToggleState(powered, juce::dontSendNotification);

    if (powered != lastPowerState)
    {
        lastPowerState = powered;
        updatePowerDependentControls(powered);

        // PWR apagado = bypass interno: los vumetros se apagan en el acto (los limpia
        // updatePowerDependentControls) y no se vuelven a alimentar hasta que se encienda.
        if (!powered)
            processor.resetVuPeakLatches();
    }

    // Sin PWR no hay audio procesado: los medidores quedan apagados. Se descartan
    // los picos acumulados para que al encender no aparezca un maximo viejo.
    if (!powered)
    {
        processor.resetVuPeakLatches();
        return;
    }

    constexpr float dt = 1.0f / 60.0f;   // = periodo del timer (startTimerHz)

    // Alimentacion estandar de ASaudioUI (la misma en todos los plugins). El modo se elige en Settings:
    //   0 = RMS     : barra y lampara siguen el RMS (promedio de ~300 ms).
    //   1 = PEAK    : barra y lampara siguen el pico real.
    //   2 = RMS+PEAK: barra RMS y lampara con el pico real.
    // El pico es el maximo retenido entre lecturas (no se pierde ningun transitorio).
    const auto meterMode = static_cast<asaudio::MeterMode> (juce::jlimit(0, 2, processor.meterMode));

    inputMeter.tick(meterMode, processor.inputLevels.read(), dt);
    outputMeter.tick(meterMode, processor.outputLevels.read(), dt);
}