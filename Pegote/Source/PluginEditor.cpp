#include "PluginEditor.h"

namespace
{
    // Tamano base de la ventana (px logicos). El zoom 75..150 % se aplica con setScaleFactor.
    // kExtraH: alto extra para que entren las filas Knee y SC-HPF debajo de la curva; estira los marcos de abajo y el Meter.
    constexpr int kExtraH = 45;
    constexpr int kBaseW = 844, kBaseH = 622 + kExtraH;

    // Fuentes embebidas: si agregaste los .ttf al proyecto se usan; si no, ASaudioUI cae en fuentes
    // del sistema y la tipografia NO es fiel al catalogo.
    juce::Typeface::Ptr loadEmbeddedFont (const char* resourceName)
    {
       #if __has_include("BinaryData.h")
        int size = 0;
        if (auto* data = BinaryData::getNamedResource (resourceName, size))
            return juce::Typeface::createSystemTypefaceFor (data, (size_t) size);
       #endif
        juce::ignoreUnused (resourceName);
        return nullptr;
    }
}

BusCompAudioProcessorEditor::BusCompAudioProcessorEditor (BusCompAudioProcessor& p)
    : juce::AudioProcessorEditor (&p), proc (p)
{
    auto medium = loadEmbeddedFont ("BarlowCondensedMedium_ttf");
    auto semi   = loadEmbeddedFont ("BarlowCondensedSemiBold_ttf");
    auto brand  = loadEmbeddedFont ("BodoniModaSemiBoldItalic_ttf");
    if (semi != nullptr && brand != nullptr)
        asaudio::Fonts::setTypefaces (medium != nullptr ? medium : semi, semi, brand);

    const int labelCol = juce::jmax (kneeRow.naturalLabelWidth(), scHpfRow.naturalLabelWidth());   // misma columna de nombre = diales alineados
    kneeRow.fit (labelCol);                                 // el ancho de cada fila depende del texto del nombre: despues de registrar las fuentes
    scHpfRow.fit (labelCol);

    pCompIn    = proc.apvts.getRawParameterValue ("compIn");
    pThreshold = proc.apvts.getRawParameterValue ("threshold");
    pRatio     = proc.apvts.getRawParameterValue ("ratio");
    pMakeup    = proc.apvts.getRawParameterValue ("makeup");
    pMix       = proc.apvts.getRawParameterValue ("mix");
    pKnee      = proc.apvts.getRawParameterValue ("knee");

    setLookAndFeel (&lnf);
    setSize (kBaseW, kBaseH);
    addAndMakeVisible (panel);
    panel.setBounds (0, 0, kBaseW, kBaseH);
    panel.setPluginName ("Pegote");

    // ---- marcos + placas (brass: medicion y controles) ----
    //  Fila de arriba: Controls (Threshold, Ratio, Attack, Release en una sola fila, con los CENTROS de los dials en la
    //  misma linea horizontal, y = 180).
    //  Fila de abajo: Compression (curva + GR) y Output (Makeup arriba, Mix abajo).
    //  A la derecha, a todo el alto: Meter (IN y OUT estirados, y PWR abajo).
    //  Los marcos de abajo terminan en y = 586; la ventana deja 36 px debajo para que no tapen los tornillos del panel.
    addFrame ({   8,  74, 644, 192 }, "CONTROLS",    true);
    addFrame ({   8, 274, 380, 312 + kExtraH }, "COMPRESSION", true);
    addFrame ({ 396, 274, 256, 312 + kExtraH }, "OUTPUT",      true);
    addFrame ({ 660,  74, 176, 512 + kExtraH }, "METER",       true);

    // ---- Meter: Input y Output estirados a lo largo del marco, con PWR debajo de todo ----
    meterIn.setSize  (asaudio::ASLedMeter::moduleWidth, 410 + kExtraH);
    meterOut.setSize (asaudio::ASLedMeter::moduleWidth, 410 + kExtraH);
    place (meterIn,  664,  88);
    place (meterOut, 748,  88);
    place (pwr,      688, 506 + kExtraH);
    // un clic en el numero/lampara de maximo de cualquiera de los dos reinicia AMBOS medidores
    meterIn.onPeakReset  = [this] { meterOut.resetPeak(); };
    meterOut.onPeakReset = [this] { meterIn.resetPeak(); };

    // ---- Compression: curva de transferencia (modo dB) + medidor de GR de su misma altura ----
    place (curve,    51, 314);
    place (meterGr, 303, 314);

    // ---- Knee: fila debajo de la curva (se ubica segun el alto real de la curva); al moverlo la curva se redibuja ----
    {
        const int curveH = curve.getHeight() > 50 ? curve.getHeight() : 240;
        // (el ancho de la fila lo fija fit(): nombre + knob)
        // (el doble clic de Knee vuelve al valor por defecto del parametro: se fija despues de crear el attachment)
        place (kneeRow, curve.getX(), curve.getY() + curveH + 10);

        // SC-HPF: justo debajo de Knee (mismo x, misma separacion nombre -> knob)
        scHpfRow.knob.setDoubleClickReturnValue (true, 0.0);         // doble clic = OFF
        place (scHpfRow, curve.getX(), kneeRow.getBottom() + 4);
    }
    curve.setCurve ([thr = pThreshold, rat = pRatio, mk = pMakeup, mx = pMix, kn = pKnee, on = pCompIn] (float inDb)
    {
        // funcion pura: dBFS de entrada -> dBFS de salida (misma ley que el engine, sin dinamica), con la mezcla dry/wet
        if (on->load() < 0.5f)
            return inDb;
        const float compressed = buscomp::Compressor::staticOutputDb (inDb, thr->load(), (int) rat->load(), mk->load(), kn->load());
        return buscomp::Compressor::parallelMixDb (inDb, compressed, mx->load() * 0.01f);
    });

    // ---- controles de la fila Controls: NOMBRE ARRIBA ----
    // Cada celda es la esquina superior izquierda (x, y) en px logicos. Los 4 comparten y = 90: el nombre ocupa y = 90..110 y
    // el centro del dial queda en y = 180. Las celdas se superponen (son transparentes); lo que cuenta es el centro:
    //     Threshold: celda x = 0    -> centro del dial en x =  72     (celda de 144 de ancho)
    //     Ratio:     celda x = 122  -> centro del dial en x = 232     (celda de 220 de ancho)
    //     Attack:    celda x = 282  -> centro del dial en x = 392
    //     Release:   celda x = 442  -> centro del dial en x = 552
    // Para mover un control: cambia su x (izquierda/derecha) o su y (arriba/abajo) en el place() de abajo; el nombre
    // viaja con el control. Para mantener los dials alineados, Threshold y los rotarios deben tener el MISMO y.
    constexpr float kRotarySpread = 0.0f;                 // 0 = original de la libreria; 10 era "muy separado"
    for (auto* r : { &ratio, &attack, &release })
    {
        r->setSpread (kRotarySpread);
        r->setLabelOnTop (true);                          // nombre arriba del dial
    }
    threshold.setLabelOnTop (true, 42);                   // dial a 42 px del borde de la celda = a la misma altura que el de los rotarios
    place (threshold,   0, 90);
    place (ratio,     122, 90);
    place (attack,    282, 90);
    place (release,   442, 90);

    // Rotulos de la fila Controls: los dibuja el editor para que los cuatro tengan el mismo tipo, tamano y alto
    // (ASKnob y ASRotarySwitch dibujan el suyo con fuente y caja distintas). Los controles quedan con el rotulo vacio.
    threshold.setLabelText ({}); ratio.setLabelText ({}); attack.setLabelText ({}); release.setLabelText ({});
    threshold.setTitle ("Threshold"); ratio.setTitle ("Ratio"); attack.setTitle ("Attack (ms)"); release.setTitle ("Release (s)");
    auto caption = [this] (ControlCaption& cap, juce::Component& ctl)
    { place (cap, ctl.getX() + (ctl.getWidth() - cap.getWidth()) / 2, ctl.getY()); };   // centrado sobre el control, a su misma y
    caption (capThreshold, threshold);
    caption (capRatio,     ratio);
    caption (capAttack,    attack);
    caption (capRelease,   release);
    // Output: Makeup arriba, Mix abajo
    place (makeup,    452, 280 + kExtraH / 3);
    place (mix,       452, 429 + 2 * kExtraH / 3);

    // ---- attachments (los controles no conocen el parametro: se vinculan aca) ----
    auto& v = proc.apvts;
    aThreshold = std::make_unique<APVTS::SliderAttachment> (v, "threshold", threshold);
    aMakeup    = std::make_unique<APVTS::SliderAttachment> (v, "makeup",    makeup);
    aMix       = std::make_unique<APVTS::SliderAttachment> (v, "mix",       mix);
    aRatio     = std::make_unique<APVTS::SliderAttachment> (v, "ratio",     ratio);
    aAttack    = std::make_unique<APVTS::SliderAttachment> (v, "attack",    attack);
    aRelease   = std::make_unique<APVTS::SliderAttachment> (v, "release",   release);
    aPwr       = std::make_unique<APVTS::ButtonAttachment> (v, "compIn",    pwr);
    aKnee      = std::make_unique<APVTS::SliderAttachment> (v, "knee",      kneeRow.knob);
    aScHpf     = std::make_unique<APVTS::SliderAttachment> (v, "scHpf",     scHpfRow.knob);

    // doble clic en Knee = valor por defecto del parametro (14.3 dB)
    if (auto* kneeParam = v.getParameter ("knee"))
        kneeRow.knob.setDoubleClickReturnValue (true, kneeParam->convertFrom0to1 (kneeParam->getDefaultValue()));

    // oversampling (ajustes): el dropdown trae "1x/2x/4x/8x" de fabrica; se reemplazan por Off/x2/x4/x8 antes del attachment
    // (ids 1..N = indice de la opcion del parametro)
    settings.oversampling.clear (juce::dontSendNotification);
    settings.oversampling.addItemList ({ "Off", "x2", "x4", "x8" }, 1);
    aOversampling = std::make_unique<APVTS::ComboBoxAttachment> (v, "oversampling", settings.oversampling);

    // ---- panel de ajustes: solo las filas que usa Pegote; los valores van al ValueTree de UI ----
    addChildComponent (settings);
    settings.setBounds (0, 0, kBaseW, kBaseH);
    settings.setVisibleRows (asaudio::ASSettingsPanel::windowSizeRow
                           | asaudio::ASSettingsPanel::oversamplingRow
                           | asaudio::ASSettingsPanel::scopeStyleRow
                           | asaudio::ASSettingsPanel::themeRow
                           | asaudio::ASSettingsPanel::meterModeRow);
    panel.getGearButton().onClick = [this] { settings.open(); };

    auto saveAndApply = [this] (const char* key, const juce::var& value)
    { proc.getUiState().setProperty (key, value, nullptr); applyUiSettings(); };

    settings.theme.onChange       = [this, saveAndApply] { saveAndApply ("theme", settings.theme.getText()); };
    settings.scopeStyle.onChange  = [this, saveAndApply] { saveAndApply ("scope", settings.scopeStyle.getSelectedItemIndex()); };
    settings.windowSize.onChange  = [this, saveAndApply] { saveAndApply ("zoom",  settings.windowSize.getSelectedItemIndex()); };
    settings.meterMode.onChange   = [this, saveAndApply] { saveAndApply ("meterMode", settings.meterMode.getSelectedItemIndex()); };

    // restaurar el estado guardado en los widgets de ajustes
    {
        auto ui = proc.getUiState();
        const int themeIdx = ui.getProperty ("theme", "DEFAULT").toString().equalsIgnoreCase ("BLACK") ? 1 : 0;
        settings.theme.setSelectedItemIndex (themeIdx, juce::dontSendNotification);
        settings.scopeStyle.setSelectedItemIndex ((int) ui.getProperty ("scope", 1), juce::dontSendNotification);
        settings.windowSize.setSelectedItemIndex ((int) ui.getProperty ("zoom", 1), juce::dontSendNotification);
        settings.meterMode.setSelectedItemIndex ((int) ui.getProperty ("meterMode", 1), juce::dontSendNotification);   // 1 = PEAK
    }
    applyUiSettings();
    lastPowered = pCompIn->load() > 0.5f;
    applyPowerState (lastPowered);
    startTimerHz (60);
}

BusCompAudioProcessorEditor::~BusCompAudioProcessorEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void BusCompAudioProcessorEditor::applyUiSettings()
{
    auto ui = proc.getUiState();
    lnf.setTheme (asaudio::Theme::byName (ui.getProperty ("theme", "DEFAULT").toString()), this);
    curve.setStyle ((int) ui.getProperty ("scope", 1) == 1 ? asaudio::ASTransferCurve::Style::phosphor
                                                           : asaudio::ASTransferCurve::Style::ink);

    // lectura del medidor de GR: fija en modo MAX (reduccion maxima retenida; clic en el numero la reinicia)
    meterGr.setReadoutMode (asaudio::ASGainReduction::ReadoutMode::maxHold);

    const int newMode = juce::jlimit (0, 2, (int) ui.getProperty ("meterMode", 1));
    if (newMode != meterMode)
    {
        meterMode = newMode;
        meterIn.resetPeak();                    // las barras cambian de magnitud: empezar limpio
        meterOut.resetPeak();
    }

    static const float zoom[] { 0.75f, 1.0f, 1.25f, 1.5f };
    const float z = zoom[juce::jlimit (0, 3, (int) ui.getProperty ("zoom", 1))];

    // El zoom se aplica al contenido (panel y ajustes), no al editor, para no pisar el factor de escala que
    // pueda poner el host. Es el mismo mecanismo que usan MidSideControl y Chimichurri.
    const auto scale = juce::AffineTransform::scale (z);
    panel.setTransform (scale);
    settings.setTransform (scale);
    setSize (juce::roundToInt ((float) kBaseW * z), juce::roundToInt ((float) kBaseH * z));
}

// PWR abajo (compresor fuera): efecto estandar de ASaudioUI. Controles semitransparentes y sin interaccion, vumetros
// apagados y curva de transferencia apagada. El PWR no se toca (hay que poder volver a encenderlo).
void BusCompAudioProcessorEditor::applyPowerState (bool on)
{
    asaudio::style::applyPowerState (on,
        { &threshold, &ratio, &attack, &release, &makeup, &mix, &kneeRow, &scHpfRow,
          &capThreshold, &capRatio, &capAttack, &capRelease },
        { &meterIn, &meterOut },
        { &curve });
}

void BusCompAudioProcessorEditor::resized()
{
    panel.setBounds (0, 0, kBaseW, kBaseH);
    settings.setBounds (0, 0, kBaseW, kBaseH);
}

void BusCompAudioProcessorEditor::place (juce::Component& c, int x, int y)
{
    panel.addAndMakeVisible (c);
    c.setTopLeftPosition (x, y);
}

asaudio::ASGroupFrame& BusCompAudioProcessorEditor::addFrame (juce::Rectangle<int> r, const juce::String& plate, bool brass)
{
    auto f = std::make_unique<asaudio::ASGroupFrame> (plate, brass ? asaudio::ASPlate::Variant::brass
                                                                    : asaudio::ASPlate::Variant::dark);
    panel.addAndMakeVisible (*f);
    f->setBounds (asaudio::ASGroupFrame::boundsForFrame (r));
    frames.push_back (std::move (f));
    return *frames.back();
}

void BusCompAudioProcessorEditor::feedLedMeter (asaudio::ASLedMeter& m,
                                                const BusCompAudioProcessor::ChannelLevels& c, float dt) const
{
    // Alimentacion estandar de ASaudioUI (la misma en todos los plugins): 0 RMS, 1 PEAK, 2 RMS+PEAK
    m.tick (static_cast<asaudio::MeterMode> (meterMode), c, dt);
}

void BusCompAudioProcessorEditor::timerCallback()
{
    constexpr float dt = 1.0f / 60.0f;
    const bool on = pCompIn->load() > 0.5f;

    if (on != lastPowered)
    {
        lastPowered = on;
        applyPowerState (on);
    }
    const float mk = pMakeup->load();
    const float mixAmt = pMix->load() * 0.01f;
    const auto m = proc.takeMeterSnapshot();

    // ---- METER: Input y Output; la reduccion de ganancia va junto a la curva ----
    feedLedMeter (meterIn,  m.in,  dt);
    meterGr.tick (m.grDb, dt);
    feedLedMeter (meterOut, m.out, dt);

    // ---- curva de transferencia ----
    // la curva depende de los parametros: se repinta solo si cambiaron
    const std::array<float, 6> now { pThreshold->load(), pRatio->load(), mk, mixAmt, on ? 1.0f : 0.0f, pKnee->load() };
    if (now != lastCurveParams) { lastCurveParams = now; curve.repaint(); }

    // punto de operacion: (pico de entrada, salida estimada con GR, makeup y mezcla); sin senal se oculta
    const float inPeakDb = juce::jmax (m.in.peakDb[0], m.in.peakDb[1]);
    if (inPeakDb > -60.0f)
    {
        const float outDb = on ? buscomp::Compressor::parallelMixDb (inPeakDb, inPeakDb - m.grDb + mk, mixAmt) : inPeakDb;
        curve.setOperatingPoint (inPeakDb, outDb);
        pointShown = true;
    }
    else if (pointShown)
    {
        curve.clearOperatingPoint();
        pointShown = false;
    }

    // texto "GR x dB": sube al instante, cae suave (solo visual); en bypass se oculta
    grShown = m.grDb > grShown ? m.grDb : grShown + 0.15f * (m.grDb - grShown);
    const float grText = on ? std::round (grShown * 10.0f) / 10.0f : -1.0f;
    if (grText != lastGrText) { lastGrText = grText; curve.setGainReductionDb (grText); }
}
