#include "PluginEditor.h"

namespace
{
    // Fuentes embebidas: si no estan en BinaryData se usa una fuente del sistema y la tipografia no es la del catalogo.
    juce::Typeface::Ptr loadEmbeddedFont(const char* resourceName)
    {
        int size = 0;
        if (auto* data = BinaryData::getNamedResource(resourceName, size))
            return juce::Typeface::createSystemTypefaceFor(data, (size_t)size);
        return nullptr;
    }

    float peakToDb(float p) { return juce::Decibels::gainToDecibels(p, -100.0f); }

    // Continua que el DC blocker de 20 Hz elimina de la curva: media del waveshaper sobre una senoide
    // a plena escala. Es el desplazamiento vertical que separa la curva estatica de la respuesta real
    // (la que mide un analizador de transferencia a 0 dBFS).
    float curveDcOffset (const sat::ShapeParams& sp) noexcept
    {
        constexpr int n = 180;
        float sum = 0.0f;
        for (int i = 0; i < n; ++i)
            sum += sat::staticCurve (sp, std::sin (juce::MathConstants<float>::twoPi * (float) i / (float) n));
        return sum / (float) n;
    }
}

SatEditor::SatEditor(SatProcessor& p) : juce::AudioProcessorEditor(&p), proc(p)
{
    auto medium = loadEmbeddedFont("BarlowCondensedMedium_ttf");
    auto semi   = loadEmbeddedFont("BarlowCondensedSemiBold_ttf");
    auto brand  = loadEmbeddedFont("BodoniModaSemiBoldItalic_ttf");
    if (semi != nullptr && brand != nullptr)
        asaudio::Fonts::setTypefaces(medium != nullptr ? medium : semi, semi, brand);

    setLookAndFeel(&lnf);
    addAndMakeVisible(panel);
    panel.setPluginName(SAT_PLUGIN_TITLE);
    panel.getGearButton().setVisible(true);           // ajustes: oversampling, curva, tema y headroom

    const auto& theme = lnf.getTheme();

    // ---- marcos (los bounds incluyen 12 px por encima del marco: la placa) ----
    auto addFrame = [this](juce::Rectangle<int> r, const char* plate)
    {
        auto f = std::make_unique<asaudio::ASGroupFrame>(plate, asaudio::ASPlate::Variant::brass);
        panel.addAndMakeVisible(*f);
        f->setBounds(asaudio::ASGroupFrame::boundsForFrame(r));
        frames.push_back(std::move(f));
    };
    // Tres columnas: DRIVE | CONTROLS | METER (METER mas angosto: solo los dos vumetros)
    addFrame({  18, 76, 300, 528 }, "DRIVE");
    addFrame({ 330, 76, 300, 528 }, "CONTROLS");
    addFrame({ 642, 76, 210, 528 }, "METER");

    // ---- rotulos de las filas (misma tipografia que los knobs: Barlow 14.5 px, tracking 0.05) ----
    auto setupTag = [&](juce::Label& l, const char* text, float size)
    {
        l.setText(text, juce::dontSendNotification);
        l.setFont(asaudio::Fonts::label(size, true, 0.05f));
        l.setJustificationType(juce::Justification::centred);
        l.setColour(juce::Label::textColourId, theme.ink);
        l.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        l.setInterceptsMouseClicks(false, false);
        panel.addAndMakeVisible(l);
    };
    setupTag(modeLabel, "Mode", 14.5f); setupTag(speedLabel, "Speed", 14.5f);

    // ---- TYPE: rotary switch de la libreria (7 posiciones A..G) ----
    {
        juce::StringArray typeNames;
        for (int t = 0; t < sat::catalog::numTypes; ++t) typeNames.add(sat::catalog::types[t].name);
        typeRotary.setPositionLabels(typeNames);
        typeRotary.setLabelText("Type");
        typeRotary.setSpread(10.0f);                 // 7 posiciones: separa las etiquetas del dial
        typeRotary.setTooltip("Type: picks the saturation voicing family (A..G).");
        panel.addAndMakeVisible(typeRotary);
    }

    // ---- botones MODE / SPEED ----
    for (int m = 0; m < kMaxModes; ++m)
    {
        auto b = std::make_unique<asaudio::ASPushButton>("", asaudio::ASPushButton::Type::latch);
        b->setRadioGroupId(1002);
        b->onClick = [this, m]
            {
                if (!modeButtons[(size_t)m]->getToggleState()) return;
                const int v = currentVoicing();
                const int first = sat::catalog::types[sat::catalog::voicings[v].type].firstVoicing;
                setChoice("voicing", first + m);
            };
        panel.addChildComponent(*b); modeButtons.push_back(std::move(b));
    }
    for (int s = 0; s < 3; ++s)
    {
        auto b = std::make_unique<asaudio::ASPushButton>(sat::catalog::speedNames[s], asaudio::ASPushButton::Type::latch);
        b->setRadioGroupId(1003);
        b->onClick = [this, s] { if (speedButtons[(size_t)s]->getToggleState()) setChoice("speed", s); };
        panel.addChildComponent(*b); speedButtons.push_back(std::move(b));
    }

    // ---- knobs ----
    auto setupKnob = [&](asaudio::ASKnob& k, int decimals, bool bipolar)
    {
        k.rawTextFromValue = [decimals](double val) { return juce::String(val, decimals); };   // texto al editar (sin unidad)
        if (bipolar) k.setBipolar(true);
        panel.addAndMakeVisible(k);
    };
    setupKnob(inputKnob,    1, false);      // 0 dB no esta al centro del recorrido (-12..+36): sin detente bipolar
    setupKnob(outputKnob,   1, false);      // idem, -36..+12
    setupKnob(biasKnob,     0, true);
    setupKnob(toneKnob,     1, true);
    setupKnob(mixKnob,      0, false);

    inputKnob.setTooltip("Level into the saturator. The output is compensated by the same amount, so the level stays the same and only the character changes.");
    outputKnob.setTooltip("Output trim, after saturation.");
    biasKnob.setTooltip("Moves the operating point of the curve: more even harmonics. 0 = the original curve.");
    toneKnob.setTooltip("Tilt: negative = more bass, positive = more treble.");
    mixKnob.setTooltip("Dry/wet between the input and the saturated signal.");
    headroomKnob.setTooltip("Calibration: scales the saturator ceiling. + = more headroom (saturates later), - = saturates earlier.");

    // ---- medidores y curva ----
    panel.addAndMakeVisible(meterIn); panel.addAndMakeVisible(meterOut);

    // switch LINK (ASToggleSwitch): enlaza INPUT -> OUTPUT (el enlace lo hace el editor, no el motor)
    panel.addAndMakeVisible(linkSwitch);
    linkSwitch.setTooltip("Link: moving INPUT moves OUTPUT the same amount the other way, so the level stays the same "
                          "and only the saturation changes. Moving OUTPUT never moves INPUT.");

    // switch PWR (ASToggleSwitch): encendido = plugin activo, apagado = bypass seco
    panel.addAndMakeVisible(pwrSwitch);
    pwrSwitch.setTooltip("Power: turns the plugin on/off (off = dry bypass).");

    // label debajo de la curva en el cuadro DRIVE
    driveLabel.setText("Transfer Curve", juce::dontSendNotification);
    driveLabel.setFont(asaudio::Fonts::label(14.5f, true, 0.05f));
    driveLabel.setJustificationType(juce::Justification::centred);
    driveLabel.setColour(juce::Label::textColourId, theme.ink);
    driveLabel.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    driveLabel.setInterceptsMouseClicks(false, false);
    panel.addAndMakeVisible(driveLabel);

    panel.addAndMakeVisible(curve);
    curve.setCurve([this](float x) { return (sat::staticCurve(shownSp, x) - shownDc) * shownScale; });

    // el switch LINK: mover INPUT mueve OUTPUT (nunca al reves). Solo interaccion del usuario,
    // asi la automatizacion y la carga de estado no se pisan.
    inputKnob.onUserChange = [this](double deltaDb)
    {
        if (std::fabs(deltaDb) > 1.0e-9) linkOutputToInput(deltaDb);
    };

    // ---- attachments (los controles no conocen el parametro) ----
    auto& v = proc.apvts;
    inputAtt    = std::make_unique<SliderAtt>(v, "input",    inputKnob);
    outputAtt   = std::make_unique<SliderAtt>(v, "output",   outputKnob);
    biasAtt     = std::make_unique<SliderAtt>(v, "bias",     biasKnob);
    toneAtt     = std::make_unique<SliderAtt>(v, "tone",     toneKnob);
    mixAtt      = std::make_unique<SliderAtt>(v, "mix",      mixKnob);
    headroomAtt = std::make_unique<SliderAtt>(v, "headroom", headroomKnob);
    linkAtt     = std::make_unique<ButtonAtt>(v, "link",     linkSwitch);
    pwrAtt      = std::make_unique<ButtonAtt>(v, "power",    pwrSwitch);  // switch arriba = plugin encendido

    // ---- ajustes (ruedita): oversampling, estilo de la curva, tema, sensibilidad y headroom ----
    addChildComponent(settings);
    settings.setVisibleRows(asaudio::ASSettingsPanel::windowSizeRow
                          | asaudio::ASSettingsPanel::themeRow
                          | asaudio::ASSettingsPanel::scopeStyleRow
                          | asaudio::ASSettingsPanel::meterModeRow
                          | asaudio::ASSettingsPanel::oversamplingRow
                          | asaudio::ASSettingsPanel::customRow);
    // orden pedido: Window size, Theme, Scope style, Meter, Oversampling, Sensitivity / Headroom
    settings.setRowOrder({ asaudio::ASSettingsPanel::windowSizeRow,
                           asaudio::ASSettingsPanel::themeRow,
                           asaudio::ASSettingsPanel::scopeStyleRow,
                           asaudio::ASSettingsPanel::meterModeRow,
                           asaudio::ASSettingsPanel::oversamplingRow,
                           asaudio::ASSettingsPanel::customRow });
    
    // fila del modal: sensibilidad (ajuste interno) + Headroom
    calibrationRow = std::make_unique<CalibrationRow>();
    calibrationRow->setKnob(headroomKnob);
    calibrationRow->onSensChange = [this](float db)
    {
        proc.setSensitivityDb(db);
        proc.getUiState().setProperty("sensDb", db, nullptr);
    };
    settings.setCustomRow("Sensitivity / Headroom", calibrationRow.get());

    // sensibilidad guardada en "UI" (por defecto -12 dB): se aplica al motor y al selector
    {
        const auto ui = proc.getUiState();
        const float db = juce::jlimit(-18.0f, 0.0f, (float)(double)ui.getProperty("sensDb", SatEngine::kDefaultSensDb));
        proc.setSensitivityDb(db);
        calibrationRow->setSensDb(db);
    }
    panel.getGearButton().onClick = [this] { settings.open(); };

    // el dropdown trae "1x/2x/4x/8x": se reemplazan por Off/x2/x4/x8 antes del attachment (ids 1..4 = indice del parametro)
    settings.oversampling.clear(juce::dontSendNotification);
    settings.oversampling.addItemList({ "Off", "x2", "x4", "x8" }, 1);
    osAtt = std::make_unique<ComboAtt>(v, "oversampling", settings.oversampling);

    auto saveUi = [this](const char* key, const juce::var& value)
    {
        proc.getUiState().setProperty(key, value, nullptr);
        applyUiSettings();
    };
    settings.theme.onChange      = [this, saveUi] { saveUi("theme", settings.theme.getText()); };
    settings.scopeStyle.onChange = [this, saveUi] { saveUi("scope", settings.scopeStyle.getSelectedItemIndex()); };
    settings.windowSize.onChange = [this]
    {
        const float zoom = asaudio::style::zoomForIndex(settings.windowSize.getSelectedItemIndex());
        proc.getUiState().setProperty("zoom", (double)zoom, nullptr);
        applyZoom(zoom);
    };
    settings.meterMode.onChange  = [this]
    {
        const int mode = juce::jlimit(0, 2, settings.meterMode.getSelectedItemIndex());
        proc.getUiState().setProperty("meter", mode, nullptr);
    };
    {
        auto ui = proc.getUiState();
        settings.theme.setSelectedItemIndex(ui.getProperty("theme", "DEFAULT").toString().equalsIgnoreCase("BLACK") ? 1 : 0,
                                            juce::dontSendNotification);
        settings.scopeStyle.setSelectedItemIndex(juce::jlimit(0, 1, (int)ui.getProperty("scope", 1)), juce::dontSendNotification);
        settings.windowSize.setSelectedItemIndex(asaudio::style::zoomIndexFor((float)(double)ui.getProperty("zoom", 1.0)),
                                                  juce::dontSendNotification);
        const int savedMeter = juce::jlimit(0, 2, (int)ui.getProperty("meter", 0));   // default: RMS
        settings.meterMode.setSelectedItemIndex(savedMeter, juce::dontSendNotification);
    }
    applyUiSettings();

    mixKnob.setDoubleClickReturnValue(true, 100.0);
    inputKnob.setDoubleClickReturnValue(true, 0.0);
    outputKnob.setDoubleClickReturnValue(true, 0.0);

    showVoicing(currentVoicing());
    updateCurve();
    startTimerHz(30);
    applyZoom(asaudio::style::zoomForIndex(settings.windowSize.getSelectedItemIndex()));   // tamano final ya escalado

    // estado inicial del PWR: el efecto estandar se aplica tambien al abrir el editor
    if (auto* pp = proc.apvts.getRawParameterValue("power"))
        lastPowered = pp->load() > 0.5f;
    applyPowerState(lastPowered);
}

SatEditor::~SatEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

int SatEditor::currentVoicing() const
{
    return juce::jlimit(0, sat::catalog::numVoicings - 1, (int)proc.apvts.getRawParameterValue("voicing")->load());
}

bool SatEditor::linkOn() const
{
    return linkSwitch.getToggleState();
}

void SatEditor::linkOutputToInput(double deltaDb)
{
    if (!linkOn() || deltaDb == 0.0) return;
    if (auto* p = proc.apvts.getParameter("output"))
    {
        const double outDb = (double)p->convertFrom0to1(p->getValue()) - deltaDb;
        p->setValueNotifyingHost(p->convertTo0to1((float)juce::jlimit(-36.0, 12.0, outDb)));
    }
}

void SatEditor::updateCurve()
{
    // La curva es la del WAVESHAPER (entrada -> salida), sin EQ ni Tone. El Headroom NO se aplica:
    // es una recalibracion del motor, no la forma de la curva.
    // Se dibuja calibrada (makeup del modo) y con la continua que el DC blocker de 20 Hz elimina del
    // motor restada: es la curva que mide un analizador de transferencia a 0 dBFS.
    sat::ShapeParams sp{}; float mk = 0.0f;
    proc.getEngine().getCurve(sp, mk);

    // BIAS: getCurve devuelve el bias de la tabla; el motor suma bias * kBiasRange al punto de trabajo.
    // Se aplica tambien aca para que la curva (y su correccion de continua) acompanen al knob BIAS.
    if (auto* pb = proc.apvts.getRawParameterValue("bias"))
        sp.bb += (pb->load() / 100.0f) * SatEngine::kBiasRange;

    const float scale = std::pow(10.0f, mk / 20.0f);
    const float dc = curveDcOffset(sp);

    const std::array<float, 11> now { sp.g_db, sp.Lp, sp.Ln, sp.p, sp.bb, sp.q, sp.k, sp.tauA, sp.tauR, scale, dc };
    if (now != lastCurve)
    {
        lastCurve = now; shownSp = sp; shownScale = scale; shownDc = dc;
        curve.repaint();
    }
}

void SatEditor::applyUiSettings()
{
    // ajustes guardados en el ValueTree "UI" del estado del plugin (no son parametros)
    auto ui = proc.getUiState();
    lnf.setTheme(asaudio::Theme::byName(ui.getProperty("theme", "DEFAULT").toString()), this);
    curve.setStyle((int)ui.getProperty("scope", 1) == 1 ? asaudio::ASTransferCurve::Style::phosphor
                                                        : asaudio::ASTransferCurve::Style::ink);
    const auto& th = lnf.getTheme();
    for (auto* l : { &driveLabel, &modeLabel, &speedLabel })
        l->setColour(juce::Label::textColourId, th.ink);
}

void SatEditor::applyZoom(float zoom)
{
    // Zoom por transformacion (no setScaleFactor, que se pisa con la escala del host):
    // el contenido queda en su tamano base y el editor toma el tamano ya escalado.
    panel.setBounds(0, 0, kBaseW, kBaseH);
    settings.setBounds(0, 0, kBaseW, kBaseH);
    asaudio::style::applyZoom(*this, { &panel, &settings }, kBaseW, kBaseH, zoom);
}

void SatEditor::setChoice(const char* paramId, int index)
{
    if (auto* prm = proc.apvts.getParameter(paramId))
    {
        prm->beginChangeGesture(); prm->setValueNotifyingHost(prm->convertTo0to1((float)index)); prm->endChangeGesture();
    }
    if (juce::String(paramId) == "voicing") showVoicing(index); else shownSpeed = -2;   // fuerza refresco de velocidad
}

void SatEditor::showVoicing(int v)
{
    v = juce::jlimit(0, sat::catalog::numVoicings - 1, v);
    const auto& vi = sat::catalog::voicings[v]; const auto& ti = sat::catalog::types[vi.type];

    // ASRotarySwitch no notifica cambios por listener: el valor se sincroniza en el timer.
    if ((int)std::lround(typeRotary.getValue()) != vi.type)
        typeRotary.setValue(vi.type, juce::sendNotificationSync);
    shownRotaryType = vi.type;
    numModesShown = ti.numVoicings;
    for (int m = 0; m < kMaxModes; ++m)
    {
        auto& b = *modeButtons[(size_t)m];
        const bool vis = m < ti.numVoicings;
        if (vis) { b.setButtonText(sat::catalog::voicings[ti.firstVoicing + m].name); b.setToggleState(ti.firstVoicing + m == v, juce::dontSendNotification); }
        b.setVisible(vis);
    }
    speedShown = vi.numSpeeds > 1;
    for (auto& b : speedButtons) b->setVisible(speedShown);
    speedLabel.setVisible(speedShown);
    shownSpeed = -2; shownVoicing = v;
    resized(); repaint();
}

void SatEditor::timerCallback()
{
    // PWR: se lee del parametro (el ButtonAttachment no avisa por onClick) y solo se aplica al cambiar.
    if (auto* pp = proc.apvts.getRawParameterValue("power"))
    {
        const bool powered = pp->load() > 0.5f;
        if (powered != lastPowered) { lastPowered = powered; applyPowerState(powered); }
    }

    // TYPE: ASRotarySwitch cambia el valor por su cuenta (mouse/teclado) pero no dispara
    // onValueChange; se compara contra el ultimo tipo aplicado y se actualiza el parametro.
    const int rt = (int)std::lround(typeRotary.getValue());
    if (rt != shownRotaryType && rt >= 0 && rt < sat::catalog::numTypes)
    {
        shownRotaryType = rt;
        setChoice("voicing", sat::catalog::types[rt].firstVoicing);
    }

    // sincroniza botones con el parametro (automatizacion / carga de presets del host)
    const int v = currentVoicing();
    if (v != shownVoicing) showVoicing(v);
    const int sp = juce::jlimit(0, 2, (int)proc.apvts.getRawParameterValue("speed")->load());
    if (sp != shownSpeed) { for (int s = 0; s < 3; ++s) speedButtons[(size_t)s]->setToggleState(s == sp, juce::dontSendNotification); shownSpeed = sp; }

    // medidores: RMS / PEAK / RMS+PEAK segun el ajuste "Meter" (default PEAK)
    // LEER EL MODO DIRECTO DEL SELECTOR (ASSegmentedSelector no propaga onChange como ComboBox normal)
    const int meterMode = juce::jlimit(0, 2, settings.meterMode.getSelectedItemIndex());

    // Detectar cambio de modo para resetear picos (estilo Chimichurri)
    if (meterMode != lastMeterMode)
    {
        meterIn.resetPeak();
        meterOut.resetPeak();
        lastMeterMode = meterMode;
    }

    auto& e = proc.getEngine();
    constexpr float dt = 1.0f / 30.0f;

    // Medidores continuos (estilo Chimichurri): RMS suavizado (~300 ms) + pico instantaneo
    const float inLevelL  = e.getInLevelDb(0);
    const float inLevelR  = e.getInLevelDb(1);
    const float inPeakL   = e.getInPeakDb(0);
    const float inPeakR   = e.getInPeakDb(1);
    const float outLevelL = e.getOutLevelDb(0);
    const float outLevelR = e.getOutLevelDb(1);
    const float outPeakL  = e.getOutPeakDb(0);
    const float outPeakR  = e.getOutPeakDb(1);

    if (meterMode == 0) // RMS: barra y lampara con RMS
    {
        meterIn.tick(inLevelL, inLevelR, dt);
        meterOut.tick(outLevelL, outLevelR, dt);
    }
    else if (meterMode == 2) // RMS+PEAK: barra RMS, lampara y numero con pico
    {
        meterIn.tick(inLevelL, inLevelR, inPeakL, inPeakR, dt);
        meterOut.tick(outLevelL, outLevelR, outPeakL, outPeakR, dt);
    }
    else // PEAK (default): barra y lampara con pico
    {
        meterIn.tick(inPeakL, inPeakR, inPeakL, inPeakR, dt);
        meterOut.tick(outPeakL, outPeakR, outPeakL, outPeakR, dt);
    }

    // curva de transferencia: solo depende de tipo/modo/bias (no del nivel de entrada ni del Headroom).
    // El punto de operacion usa la muestra con SIGNO de mayor magnitud: la senal es bipolar, asi que el punto
    // recorre tambien el cuadrante negativo de la curva.
    updateCurve();
    const float sigL = e.takeSatSigned(0), sigR = e.takeSatSigned(1);
    const float sig = std::fabs(sigL) >= std::fabs(sigR) ? sigL : sigR;
    if (std::fabs(sig) > 1.0e-4f)
        curve.setOperatingPoint(sig, (sat::staticCurve(shownSp, sig) - shownDc) * shownScale);
    else curve.clearOperatingPoint();
}

// PWR abajo (bypass): efecto estandar de ASaudioUI, el mismo que usan Summing, Pegote y Chimichurri.
// Los controles (knobs, tipos, modos, SPEED, LINK y rotulos) quedan al 45 % de opacidad y sin interaccion,
// los vumetros se limpian e ignoran la senal y la curva de transferencia se apaga. Solo el PWR (y la
// ruedita de ajustes) siguen activos.
void SatEditor::applyPowerState(bool on)
{
    asaudio::style::applyPowerState(on,
        { &inputKnob, &biasKnob, &toneKnob, &mixKnob, &outputKnob, &linkSwitch, &typeRotary,
          &driveLabel, &modeLabel, &speedLabel },
        { &meterIn, &meterOut },
        { &curve });

    // TYPE/MODE (6 botones maximo) y SPEED (3): son listas dinamicas, se atenuan con el mismo criterio.
    const float alpha = on ? 1.0f : asaudio::style::poweredOffAlpha;
    auto dim = [on, alpha](juce::Component& c) { c.setEnabled(on); c.setAlpha(alpha); };

    for (auto& b : modeButtons)  if (b != nullptr) dim(*b);
    for (auto& b : speedButtons) if (b != nullptr) dim(*b);
}

void SatEditor::resized()
{
    // el contenido vive en el tamano base; el zoom se aplica por transformacion (applyZoom)
    panel.setBounds(0, 0, kBaseW, kBaseH);
    settings.setBounds(0, 0, kBaseW, kBaseH);

    // ---- DRIVE (izquierda): curva de transferencia + TYPE rotativo + MODE / SPEED ----
    // Frame bounds: x=18, y=76, w=300, h=540
    {
        const int fx = 30, fw = 276;   // 18+12, 300-24 (la altura se maneja con vy, mas abajo)

        // curva reducida (82 %) + nombre debajo
        const float s = 0.82f;
        const int cw = 240, ch = 230;               // tamano nativo del widget
        const int drawnH = 206;                     // caja visible que dibuja el widget
        const int vw = (int)std::round(cw * s);
        const int vh = (int)std::round(drawnH * s);
        const int vx = fx + (fw - vw) / 2;
        const int vy = speedShown ? 96 : 106;
        curve.setTransform(juce::AffineTransform::scale(s).translated((float)vx, (float)vy));
        curve.setBounds(0, 0, cw, ch);
        driveLabel.setBounds(fx, vy + 2 + vh + 8, fw, 20);

        // TYPE: rotary switch de 7 posiciones (220 x 135 con spread 10)
        const int rw = 220, rh = 135;
        const int curveBlockH = 2 + vh + 8 + 20;          // curva + label
        const int gap = speedShown ? 18 : 40;              // con SPEED se comprime
        const int rotaryY = vy + curveBlockH + gap;
        typeRotary.setBounds(fx + (fw - rw) / 2, rotaryY, rw, rh);

        // MODE: botones debajo del rotary. Con 3 botones ocupan el ancho visible de la curva.
        const int yMode = rotaryY + rh + gap;
        modeLabel.setBounds(fx, yMode, fw, 18);
        const int bg = 6, bh = 30;
        const int bw = (vw - 2 * bg) / 3;                 // 3 botones + 2 gaps = ancho de la curva (197 px)
        const int n = juce::jlimit(0, kMaxModes, numModesShown);
        int mx = fx + (fw - (n * bw + std::max(0, n - 1) * bg)) / 2;
        for (int m = 0; m < kMaxModes; ++m)
        {
            auto& b = *modeButtons[(size_t)m];
            if (m < n) { b.setBounds(mx, yMode + 24, bw, bh); mx += bw + bg; }
        }

        // SPEED: solo visible en voicings con varias velocidades
        const int ySpeed = yMode + 24 + bh + (speedShown ? 18 : 0);
        speedLabel.setBounds(fx, ySpeed, fw, 18);
        const int sw = 84, sg = 6;
        int sx = fx + (fw - (3 * sw + 2 * sg)) / 2;
        for (auto& b : speedButtons) { b->setBounds(sx, ySpeed + 24, sw, bh); sx += sw + sg; }
    }

    // ---- CONTROLS (centro): 3 filas de knobs ----
    // Frame bounds: x=330, y=76, w=300, h=540
    {
        const int fx = 342, fy = 88, fw = 276;   // 330+12, 76+12, 300-24
        const int kw = asaudio::ASKnob::cellWidth;   // 144
        const int kh = asaudio::ASKnob::cellHeight;  // 152
        const int contentH = 504;
        const int rowGap = 16;
        const int startY = fy + (contentH - (3 * kh + 2 * rowGap)) / 2;
        const int rowY[3] = { startY, startY + kh + rowGap, startY + 2 * (kh + rowGap) };
        const int x0 = fx + (fw - (2 * kw + 4)) / 2;

        // Fila 1: Input | Output
        inputKnob.setBounds(x0, rowY[0], kw, kh);
        outputKnob.setBounds(x0 + kw + 4, rowY[0], kw, kh);

        // Fila 2: Bias | Tone
        biasKnob.setBounds(x0, rowY[1], kw, kh);
        toneKnob.setBounds(x0 + kw + 4, rowY[1], kw, kh);

        // Fila 3: Mix (centrado)
        mixKnob.setBounds(fx + (fw - kw) / 2, rowY[2], kw, kh);
    }

    // ---- METER (derecha): vúmetros + LINK/PWR debajo ----
    // Frame bounds: x=642, y=76, w=210, h=528
    {
        const int fx = 654, fy = 88, fw = 186, contentH = 504;   // 642+12, 76+12, 210-24
        const int mw = asaudio::ASLedMeter::moduleWidth;  // 84
        const int meterH = 360;
        const int swW = 82, swH = 72, swGap = 16;

        const int top = fy + (contentH - (meterH + 24 + swH)) / 2;

        // dos vúmetros centrados
        const int mx = fx + (fw - (2 * mw + 8)) / 2;
        meterIn.setBounds(mx, top, mw, meterH);
        meterOut.setBounds(mx + mw + 8, top, mw, meterH);

        // switches LINK y PWR debajo
        const int sx = fx + (fw - (2 * swW + swGap)) / 2;
        linkSwitch.setBounds(sx, top + meterH + 24, swW, swH);
        pwrSwitch.setBounds(sx + swW + swGap, top + meterH + 24, swW, swH);
    }
}
