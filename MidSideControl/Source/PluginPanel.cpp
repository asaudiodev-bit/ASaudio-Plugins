#include "PluginPanel.h"

namespace
{
    using P = MidSideVolumeAudioProcessor;

    juce::RangedAudioParameter& param (P& p, const char* id)
    {
        return *p.apvts.getParameter (id);
    }

    juce::String dbText (double v)
    {
        if (v <= (double) P::minusInfinityDb + 0.01)
            return juce::String::fromUTF8 ("-\xe2\x88\x9e");
        return juce::String (v > 0.0 ? "+" : "") + juce::String (v, 1) + " dB";
    }

    juce::String panText (double v)
    {
        const int pct = (int) std::lround (std::abs (v) * 100.0);
        if (pct == 0)
            return "C";
        return juce::String (v < 0.0 ? "L " : "R ") + juce::String (pct);
    }

    // Texto que se edita con doble clic: el que da el propio parametro (L30, -inf, 1.5k, off...)
    std::function<juce::String (double)> editText (juce::RangedAudioParameter& prm)
    {
        return [&prm] (double v) { return prm.getText (prm.convertTo0to1 ((float) v), 0); };
    }

    constexpr int kScopeMaxPoints = 900;       // el goniometro dibuja hasta ~900 puntos por cuadro
}

PluginPanel::PluginPanel (MidSideVolumeAudioProcessor& p, UiSettings& s, asaudio::ASaudioLookAndFeel& lf,
                          std::function<void (float)> zoomChanged)
    : processor (p), settings (s), laf (lf), onZoomChanged (std::move (zoomChanged))
{
    setOpaque (false);
    setTitle ("Mid-Side Control");

    addAndMakeVisible (panel);
    panel.setBounds (0, 0, baseWidth, baseHeight);
    panel.setPluginName ("Mid-Side Control");

    // ---- marcos ----
    addFrame ({ 24,  74, 190, 334 }, "MID / SIDE");
    addFrame ({ 234, 74, 302, 334 }, "STEREO SCOPE");
    addFrame ({ 24, 436, 512, 188 }, "UTILITY");

    // ---- controles ----
    // Los faders van de -inf (= minimo del parametro) a +24 dB: escala plus24, ANTES de los attachments.
    midFader.setScale  (asaudio::ASFader::Scale::plus24 (P::minusInfinityDb));
    sideFader.setScale (asaudio::ASFader::Scale::plus24 (P::minusInfinityDb));

    place (midFader,  40, 90);
    place (sideFader, 135, 90);
    place (gonio,       265, 93);
    place (correlation, 265, 93 + 210 + 5 + 20 + 6);      // justo debajo del goniometro (con su rotulo)
    place (panKnob,    44, 452);
    place (monoKnob,  208, 452);
    place (outputKnob, 372, 452);

    // ---- attachments (los controles no conocen el parametro: se vinculan aca) ----
    auto& v = processor.apvts;
    aMid    = std::make_unique<APVTS::SliderAttachment> (v, P::midGainId,      midFader);
    aSide   = std::make_unique<APVTS::SliderAttachment> (v, P::sideGainId,     sideFader);
    aPan    = std::make_unique<APVTS::SliderAttachment> (v, P::panId,          panKnob);
    aMono   = std::make_unique<APVTS::SliderAttachment> (v, P::monoFreqId,     monoKnob);
    aOutput = std::make_unique<APVTS::SliderAttachment> (v, P::outputVolumeId, outputKnob);

    // Formato de los valores (el attachment pone el del parametro; se reemplaza por el de siempre) y texto de edicion.
    for (auto* sl : std::initializer_list<juce::Slider*> { &midFader, &sideFader, &outputKnob })
        sl->textFromValueFunction = dbText;
    panKnob.textFromValueFunction = panText;

    panKnob.rawTextFromValue    = editText (param (processor, P::panId));
    monoKnob.rawTextFromValue   = editText (param (processor, P::monoFreqId));
    outputKnob.rawTextFromValue = editText (param (processor, P::outputVolumeId));

    // Refresca el texto de cada control con el formato nuevo (si el valor no cambio, JUCE no avisa).
    midFader.valueChanged();
    sideFader.valueChanged();
    panKnob.valueChanged();
    monoKnob.valueChanged();
    outputKnob.valueChanged();

    // ---- panel de ajustes: solo las filas que usa el plugin; los valores van al ValueTree de UI ----
    addChildComponent (settingsPanel);
    settingsPanel.setBounds (0, 0, baseWidth, baseHeight);

    // Pan law: fila extra con un dropdown vinculado al parametro (los items 1..N = indice de la opcion)
    if (auto* panLaw = dynamic_cast<juce::AudioParameterChoice*> (v.getParameter (P::panLawId)))
    {
        panLawDropdown.clear (juce::dontSendNotification);
        panLawDropdown.addItemList (panLaw->choices, 1);
        aPanLaw = std::make_unique<APVTS::ComboBoxAttachment> (v, P::panLawId, panLawDropdown);
    }
    settingsPanel.setCustomRow ("Pan law", &panLawDropdown);
    settingsPanel.setVisibleRows (asaudio::ASSettingsPanel::windowSizeRow
                                | asaudio::ASSettingsPanel::themeRow
                                | asaudio::ASSettingsPanel::customRow
                                | asaudio::ASSettingsPanel::scopeStyleRow);
    panel.getGearButton().onClick = [this] { settingsPanel.open(); };

    settingsPanel.theme.onChange = [this] { applyTheme (settingsPanel.theme.getSelectedItemIndex() == 1 ? "black" : "default"); };
    settingsPanel.scopeStyle.onChange = [this]
    {
        const bool phosphor = settingsPanel.scopeStyle.getSelectedItemIndex() == 1;
        settings.setScopeStyle (phosphor ? "phosphor" : "ink");
        gonio.setStyle (phosphor ? asaudio::ASGoniometer::Style::phosphor : asaudio::ASGoniometer::Style::ink);
    };
    settingsPanel.windowSize.onChange = [this]
    {
        const float zoom = asaudio::style::zoomForIndex (settingsPanel.windowSize.getSelectedItemIndex());
        settings.setZoom (zoom);
        if (onZoomChanged)
            onZoomChanged (zoom);
    };

    // restaurar el estado guardado en los widgets de ajustes
    {
        const int zoomIndex = asaudio::style::zoomIndexFor (settings.getZoom());

        const bool phosphor = settings.getScopeStyle().equalsIgnoreCase ("phosphor");

        settingsPanel.theme.setSelectedItemIndex (settings.getTheme().equalsIgnoreCase ("black") ? 1 : 0, juce::dontSendNotification);
        settingsPanel.scopeStyle.setSelectedItemIndex (phosphor ? 1 : 0, juce::dontSendNotification);
        settingsPanel.windowSize.setSelectedItemIndex (zoomIndex, juce::dontSendNotification);

        gonio.setStyle (phosphor ? asaudio::ASGoniometer::Style::phosphor : asaudio::ASGoniometer::Style::ink);
    }

    lastReadIndex = processor.getGoniometerWriteIndex();
    setSize (baseWidth, baseHeight);
    startTimerHz (asaudio::style::refreshHz);
}

PluginPanel::~PluginPanel()
{
    stopTimer();
}

void PluginPanel::resized()
{
    panel.setBounds (0, 0, baseWidth, baseHeight);
    settingsPanel.setBounds (0, 0, baseWidth, baseHeight);
}

void PluginPanel::applyTheme (const juce::String& name)
{
    settings.setTheme (name);
    laf.setTheme (asaudio::Theme::byName (name), this);
}

void PluginPanel::place (juce::Component& c, int x, int y)
{
    panel.addAndMakeVisible (c);
    c.setTopLeftPosition (x, y);
}

asaudio::ASGroupFrame& PluginPanel::addFrame (juce::Rectangle<int> frameRect, const juce::String& plate)
{
    auto f = std::make_unique<asaudio::ASGroupFrame> (plate, asaudio::ASPlate::Variant::brass);
    panel.addAndMakeVisible (*f);
    f->setBounds (asaudio::ASGroupFrame::boundsForFrame (frameRect));
    frames.push_back (std::move (f));
    return *frames.back();
}

//==============================================================================
void PluginPanel::timerCallback()
{
    // Un unico timer: alimenta el goniometro y la correlacion con lo que el procesador va dejando
    // (atomicos y buffer circular, sin locks).
    constexpr int N = P::goniometerBufferSize;
    const auto& mid  = processor.getGoniometerMidBuffer();
    const auto& side = processor.getGoniometerSideBuffer();

    const int current = processor.getGoniometerWriteIndex();
    int numNew = current - lastReadIndex;
    if (numNew < 0)
        numNew += N;
    numNew = juce::jmin (numNew, N);

    // auto-gain: el procesador sigue el pico de la senal; aca solo se lee. Con L = (M + S) k y R = (M - S) k el
    // goniometro de la libreria dibuja a una distancia 82 k |(M, S)| del centro: k = 0.9 / pico deja el pico al 90 % del radio.
    const float k = 0.9f / processor.getDisplayPeakLevel();

    // Mid/Side -> L/R (el goniometro de ASaudioUI recibe pares L/R)
    int idx = lastReadIndex;
    for (int i = 0; i < numNew; ++i)
    {
        const float m = mid[(size_t) idx];
        const float s = side[(size_t) idx];
        scopeL[(size_t) i] = (m + s) * k;
        scopeR[(size_t) i] = (m - s) * k;
        idx = (idx + 1) % N;
    }

    // el goniometro dibuja a lo sumo kScopeMaxPoints: usar los mas recientes
    const int shown = juce::jmin (numNew, kScopeMaxPoints);
    gonio.drawFrame (scopeL.data() + (numNew - shown), scopeR.data() + (numNew - shown), shown);
    lastReadIndex = current;

    correlation.tick (processor.getCorrelation(), 1.0f / (float) asaudio::style::refreshHz);
}
