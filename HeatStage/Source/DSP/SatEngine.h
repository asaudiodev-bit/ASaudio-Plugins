#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <array>
#include "SaturationVoice.h"
#include "PresetData.h"
#include "Catalog.h"

// Cadena completa de audio (sin interfaz):
//   entrada -> [Input] -> (seca | sobremuestreo -> motor de saturacion (Bias) -> EQ del modo -> Tone) -> Mix -> [Output]
// El motor NO compensa el Input: el enlace Input -> Output (resta el mismo dB en Output) lo hace el editor con el
// switch LINK. Asi el usuario ve moverse el knob Output y puede elegir no enlazarlos.
// Headroom: escala los techos del waveshaper (Lp/Ln). + = mas margen (satura mas tarde), - = satura antes.
//   NO forma parte de la curva que dibuja la interfaz (el grafico no cambia al mover el Headroom).
class SatEngine
{
public:
    struct Settings
    {
        int voicing = 0, speed = 1;
        float drive = 0.5f;            // 0..1
        float inputDb = 0.0f, outputDb = 0.0f;     // outputDb = Output Trim (ganancia de salida)
        float mix = 1.0f;              // 0..1
        float toneDb = 0.0f;           // -6..+6: inclinacion (tilt) alrededor de 650 Hz; positivo = mas agudos, negativo = mas graves
        float bias = 0.0f;             // -1..+1: desplaza el punto de trabajo de la curva (mas armonicos pares)
        float headroomDb = 0.0f;       // -12..+12: escala los techos del waveshaper (calibracion)
        float sensDb = -12.0f;         // 0..-18: sensibilidad de entrada (drive = -sensDb, compensado en el makeup)
    };

    static constexpr float kBiasRange = 0.6f;     // bias maximo, en unidades del techo mas bajo de la curva
    static constexpr double kTiltPivot = 650.0;
    // Sensibilidad por defecto: con -12 dB, a -12 dBFS de entrada el waveshaper recibe lo mismo que antes
    // a 0 dBFS, con la misma curva y los mismos armonicos. No es Headroom: no toca Lp/Ln ni q.
    static constexpr float kDefaultSensDb = 0.0f;

    // Compensacion de nivel por curva: cambia de Type/Mode sin que cambie el volumen percibido.
    // Valores medidos a 0 dBFS (RMS y pico), con Sensibilidad y Headroom en 0.
    // Se suma al makeup de la RAMA PROCESADA (wet), no a la senal completa: asi el nivel de salida
    // queda constante para cualquier valor de Mix (la rama seca no depende de la curva).
    // Orden = sat::catalog::voicings[].
    static constexpr float kVoiceTrimDb[sat::catalog::numVoicings] = {
        -1.8f, -1.7f,          // A1, A2
        -4.6f, -1.8f,          // B1, B2
        -0.8f, -4.1f,          // C1, C2
        -6.3f, -8.5f,          // D1, D2
        -12.6f,                // E1
        -4.6f,  0.2f,  1.4f,   // F1, F2, F3
        -0.7f, -1.8f           // G1, G2
    };

    void prepare(double sampleRate, int maxBlockSize, int numChannels)
    {
        sampleRate = sampleRate > 1000.0 ? sampleRate : 44100.0;            // algunos hosts llaman con valores raros
        maxBlockSize = std::max(maxBlockSize, 64);
        sr = sampleRate; maxBlock = maxBlockSize; numCh = juce::jlimit(1, 2, numChannels);

        // Un par de sobremuestreadores (senal procesada y seca) por factor: 1x, 2x, 4x y 8x.
        // Se crean TODOS en prepare para poder cambiar el factor desde los ajustes sin asignar memoria en el hilo de audio.
        using OS = juce::dsp::Oversampling<float>;
        for (int s = 0; s < 4; ++s)
        {
            osSet[(size_t)s].main.reset(); osSet[(size_t)s].dry.reset(); osSet[(size_t)s].latency = 0;
            if (s == 0) continue;                                        // 1x = sin sobremuestreo
            osSet[(size_t)s].main = std::make_unique<OS>((size_t)numCh, (size_t)s, OS::filterHalfBandFIREquiripple, true, true);
            osSet[(size_t)s].main->initProcessing((size_t)maxBlockSize);
            osSet[(size_t)s].main->reset();
            // la seca pasa por un sobremuestreador IDENTICO (sin procesar): asi tiene exactamente la misma fase y retardo que la mojada
            osSet[(size_t)s].dry = std::make_unique<OS>((size_t)numCh, (size_t)s, OS::filterHalfBandFIREquiripple, true, true);
            osSet[(size_t)s].dry->initProcessing((size_t)maxBlockSize);
            osSet[(size_t)s].dry->reset();
            osSet[(size_t)s].latency = (int)std::lround(osSet[(size_t)s].main->getLatencyInSamples());
        }

        const int want = requestedStages.load(std::memory_order_relaxed);
        activeStages = want >= 0 ? juce::jlimit(0, 3, want)
                                 : (sampleRate <= 50000.0 ? 2 : (sampleRate <= 100000.0 ? 1 : 0));   // automatico: 4x / 2x / sin sobremuestreo
        pendingStages = -1;
        latency = osSet[(size_t)activeStages].latency;
        const double osRate = sampleRate * (double)(1 << activeStages);
        for (int ch = 0; ch < 2; ++ch) voices[ch].prepare(osRate);
        dryBuf.setSize(numCh, maxBlockSize);
        for (auto* s : { &driveSm, &inSm, &outSm, &mixSm, &makeupSm, &toneSm, &biasSm, &sensSm }) s->reset(sampleRate, 0.05);
        current = nullptr; currentIdx = -1; wantIdx = -1; currentVoicing = 0; pendingVoicing = 0; fadeState = 0; fadeProg = 0.0f; needPrime = false; firstBlock = true; toneApplied = 1000.0f;
        fadeStep = (float)(1.0 / (0.006 * sampleRate));      // 6 ms hacia la seca y 6 ms de vuelta
        for (int ch = 0; ch < 2; ++ch)
        {
            inPeak[ch].store(0.0f);
            satSigned[ch].store(0.0f);
            outPeak[ch].store(0.0f);
            inLevelDb[ch].store(-80.0f);
            inPeakDb[ch].store(-80.0f);
            outLevelDb[ch].store(-80.0f);
            outPeakDb[ch].store(-80.0f);
        }
    }

    // 0 = sin sobremuestreo, 1 = 2x, 2 = 4x, 3 = 8x, -1 = automatico segun sample rate.
    // Se puede llamar en cualquier momento: el motor aplica el cambio en el proximo bloque con un fundido corto.
    void setOversamplingStages(int s) noexcept { requestedStages.store(s); }
    int getLatencySamples() const noexcept { return latency; }

    // Medidores continuos (estilo Chimichurri): se leen directamente desde el editor sin consumir.
    //   inLevelDb  = RMS suavizado exponencial (~300 ms) de la entrada (despues del knob Input)
    //   inPeakDb   = pico instantaneo del bloque actual en la entrada
    //   outLevelDb = RMS suavizado exponencial (~300 ms) de la salida final
    //   outPeakDb  = pico instantaneo del bloque actual en la salida
    float getInLevelDb (int ch) const noexcept { return inLevelDb[juce::jlimit(0, 1, ch)].load(std::memory_order_relaxed); }
    float getInPeakDb  (int ch) const noexcept { return inPeakDb [juce::jlimit(0, 1, ch)].load(std::memory_order_relaxed); }
    float getOutLevelDb(int ch) const noexcept { return outLevelDb[juce::jlimit(0, 1, ch)].load(std::memory_order_relaxed); }
    float getOutPeakDb (int ch) const noexcept { return outPeakDb [juce::jlimit(0, 1, ch)].load(std::memory_order_relaxed); }

    // Pico con signo para el punto de operacion en la curva (se consume al leer)
    float takeSatSigned(int ch) noexcept { return satSigned[juce::jlimit(0, 1, ch)].exchange(0.0f); }

    // Bypass (PWR apagado): el motor no procesa, pero los vumetros deben seguir vivos.
    // Actualiza los medidores con la misma logica (RMS ~300 ms + pico por bloque) usando
    // la senal que atraviesa el plugin: IN y OUT muestran lo mismo.
    void reportBypassLevels(const juce::AudioBuffer<float>& buf) noexcept
    {
        const int n = buf.getNumSamples();
        if (n <= 0) return;

        const int chs = juce::jmin(2, buf.getNumChannels());
        const float blockSeconds = (float)n / (float)juce::jmax(1.0, sr);
        const float rmsCoef = std::exp(-blockSeconds / 0.3f);

        for (int ch = 0; ch < chs; ++ch)
        {
            const float* d = buf.getReadPointer(ch);
            float pk = 0.0f;
            double energy = 0.0;

            for (int i = 0; i < n; ++i)
            {
                pk = std::max(pk, std::fabs(d[i]));
                energy += (double)d[i] * (double)d[i];
            }

            const float blockRms = (float)std::sqrt(energy / (double)n);
            const float rmsDb = blockRms > 0.0f ? juce::Decibels::gainToDecibels(blockRms, -80.0f) : -80.0f;
            const float pkDb = pk > 0.0f ? juce::Decibels::gainToDecibels(pk, -80.0f) : -80.0f;

            const float smoothed = rmsCoef * inLevelDb[ch].load(std::memory_order_relaxed)
                                 + (1.0f - rmsCoef) * rmsDb;

            inLevelDb[ch].store(smoothed, std::memory_order_relaxed);
            outLevelDb[ch].store(smoothed, std::memory_order_relaxed);
            inPeakDb[ch].store(pkDb, std::memory_order_relaxed);
            outPeakDb[ch].store(pkDb, std::memory_order_relaxed);
        }
    }
    // parametros actuales de la curva (para dibujarla en la interfaz); makeupDb = calibracion del modo.
    // El Headroom NO se publica: es una escala de calibracion del motor y no forma parte de la curva dibujada.
    void getCurve(sat::ShapeParams& sp, float& makeupDb) const noexcept
    {
        sp.g_db = cv[0].load(); sp.Lp = cv[1].load(); sp.Ln = cv[2].load(); sp.p = cv[3].load(); sp.bb = cv[4].load(); sp.q = cv[5].load();
        sp.k = cv[6].load(); sp.tauA = cv[7].load(); sp.tauR = cv[8].load(); makeupDb = cv[9].load();
    }

    void process(juce::AudioBuffer<float>& buffer, const Settings& st)
    {
        if (buffer.getNumChannels() < numCh || maxBlock < 1) return;
        if (activeStages > 0 && osSet[(size_t)activeStages].main == nullptr) return;
        // cambio de oversampling pedido desde los ajustes: fundido corto a la seca y se aplica en silencio
        const int want = requestedStages.load(std::memory_order_relaxed);
        if (want >= 0 && want != activeStages && pendingStages < 0 && fadeState == 0)
        { pendingStages = juce::jlimit(0, 3, want); fadeState = 1; fadeProg = 0.0f; }
        selectPreset(st.voicing, st.speed);
        if (firstBlock)
        {
            driveSm.setCurrentAndTargetValue(st.drive);
            inSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(st.inputDb));
            outSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(st.outputDb));
            mixSm.setCurrentAndTargetValue(st.mix);
            toneSm.setCurrentAndTargetValue(st.toneDb); biasSm.setCurrentAndTargetValue(st.bias);
            sensSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(-juce::jlimit(0.0f, 18.0f, st.sensDb)));
            makeupSm.setCurrentAndTargetValue(0.0f);
            firstBlock = false;
        }
        const int total = buffer.getNumSamples();
        for (int start = 0; start < total; start += maxBlock)
        {
            const int n = std::min(maxBlock, total - start);
            juce::AudioBuffer<float> sub(buffer.getArrayOfWritePointers(), numCh, start, n);
            processChunk(sub, st);
        }
    }

private:
    struct Tilt      // dos shelfs opuestos alrededor del pivote: gira el espectro
    {
        sat::Biquad lo, hi;
        void set(double fs, float t) { lo.set(sat::Biquad::LowShelf, fs, kTiltPivot, 0.707, -t); hi.set(sat::Biquad::HighShelf, fs, kTiltPivot, 0.707, t); }
        void reset() { lo.reset(); hi.reset(); }
        float process(float x) noexcept { return hi.process(lo.process(x)); }
    };

    static void atomicMax(std::atomic<float>& a, float v) noexcept
    {
        float cur = a.load();
        while (v > cur && !a.compare_exchange_weak(cur, v)) {}
    }

    // guarda el valor de MAYOR MAGNITUD conservando su signo (para el punto de la curva)
    static void atomicKeepPeak(std::atomic<float>& a, float v) noexcept
    {
        float cur = a.load();
        while (std::fabs(v) > std::fabs(cur) && !a.compare_exchange_weak(cur, v)) {}
    }

    // Pide un preset. Si ya hay otro sonando, hace un fundido corto hacia la senal seca, cambia en silencio y vuelve (sin click).
    void selectPreset(int voicingIndex, int speedIndex)
    {
        voicingIndex = juce::jlimit(0, sat::catalog::numVoicings - 1, voicingIndex);
        pendingVoicing = voicingIndex;
        const auto& v = sat::catalog::voicings[voicingIndex];
        const int idx = v.firstPreset + (v.numSpeeds > 1 ? juce::jlimit(0, v.numSpeeds - 1, speedIndex) : 0);
        wantIdx = idx;
        if (current == nullptr) { applyPreset(idx); fadeState = 0; return; }
        if (idx == currentIdx || fadeState == 1 || fadeState == 3) return;
        if (fadeState == 2) fadeProg = 1.0f - fadeProg;          // venia entrando: sigue desde donde estaba el nivel
        else fadeProg = 0.0f;
        fadeState = 1;
    }

    void applyPreset(int idx)
    {
        const sat::Preset* p = &sat::data::presets[idx];
        current = p; currentIdx = idx;
        currentVoicing = pendingVoicing;          // trim de nivel de la curva que va a sonar
        for (int ch = 0; ch < 2; ++ch)
        {
            voices[ch].setPre(p->hasPre, p->preF, p->preG);
            eqs[ch].set(p->eq, sr); eqs[ch].reset();
        }
        // El makeup del modo se aplica en el proximo bloque, con la rama procesada en silencio.
        needPrime = true;
    }

    // Cambia el factor de sobremuestreo en caliente. Se llama con la rama procesada en silencio (fadeState 3).
    void activateStages(int s)
    {
        activeStages = juce::jlimit(0, 3, s);
        if (auto* os = osSet[(size_t)activeStages].main.get()) os->reset();
        if (auto* os = osSet[(size_t)activeStages].dry.get()) os->reset();
        latency = osSet[(size_t)activeStages].latency;
        const double osRate = sr * (double)(1 << activeStages);
        for (int ch = 0; ch < 2; ++ch) voices[ch].prepare(osRate);
        if (current != nullptr)
            for (int ch = 0; ch < 2; ++ch) voices[ch].setPre(current->hasPre, current->preF, current->preG);
        needPrime = true;
    }

    void processChunk(juce::AudioBuffer<float>& buf, const Settings& st)
    {
        const int n = buf.getNumSamples();
        if (fadeState == 3)
        {
            // la rama procesada esta en silencio: es el momento seguro para cambiar preset y/o factor de sobremuestreo
            if (pendingStages >= 0 && pendingStages != activeStages) activateStages(pendingStages);
            pendingStages = -1;
            if (wantIdx >= 0) applyPreset(wantIdx);
            fadeState = 2; fadeProg = 0.0f;
        }

        // knob Input: se aplica a toda la senal (seca y procesada).
        // El medidor IN se toma DESPUES del knob: senal limpia -> Input -> medidor IN -> resto de la cadena.
        inSm.setTargetValue(juce::Decibels::decibelsToGain(st.inputDb));

        for (int i = 0; i < n; ++i)
        {
            const float g = inSm.getNextValue();
            for (int ch = 0; ch < numCh; ++ch) buf.getWritePointer(ch)[i] *= g;
        }

        // ----- Medidor de entrada (post-Input): RMS continuo + pico por bloque (estilo Chimichurri) -----
        const float blockSeconds = (float)n / (float)sr;
        const float rmsCoef = std::exp(-blockSeconds / 0.3f);   // ~300 ms

        for (int ch = 0; ch < numCh; ++ch)
        {
            const float* in = buf.getReadPointer(ch);
            float pk = 0.0f;
            double energy = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const float s = in[i];
                pk = std::max(pk, std::fabs(s));
                energy += (double)s * (double)s;
            }
            const float blockRms = (float)std::sqrt(energy / (double)n);
            const float blockRmsDb = blockRms > 0.0f ? juce::Decibels::gainToDecibels(blockRms, -80.0f) : -80.0f;
            const float blockPeakDb = pk > 0.0f ? juce::Decibels::gainToDecibels(pk, -80.0f) : -80.0f;

            // Suavizado exponencial del RMS
            float curRmsDb = inLevelDb[ch].load(std::memory_order_relaxed);
            inLevelDb[ch].store(rmsCoef * curRmsDb + (1.0f - rmsCoef) * blockRmsDb, std::memory_order_relaxed);
            // Pico instantaneo del bloque
            inPeakDb[ch].store(blockPeakDb, std::memory_order_relaxed);
            // Pico historico para satSigned (se consume en el editor)
            atomicMax(inPeak[ch], pk);
        }

        for (int ch = 0; ch < numCh; ++ch)        // copia para la rama seca (nivel post-Input, como antes)
            dryBuf.copyFrom(ch, 0, buf, ch, 0, n);
        { auto dBlock = juce::dsp::AudioBlock<float>(dryBuf).getSubBlock(0, (size_t)n);
          if (auto* osd = osSet[(size_t)activeStages].dry.get()) { osd->processSamplesUp(dBlock); osd->processSamplesDown(dBlock); } }

        // Sensibilidad del saturador: drive de entrada SOLO en la rama procesada. Es un drive, no un Headroom:
        // la curva f no cambia (mismos Lp/Ln/p/bb/q), la senal entra mas profunda y satura antes. Con
        // sensDb = -12, a -12 dBFS el waveshaper recibe lo mismo que antes a 0 dBFS -> mismos armonicos.
        // El makeup la compensa (makeup = calibracion + sensDb), asi la salida queda al mismo nivel sin
        // tocar el knob OUTPUT. La rama seca (Mix) no recibe ni drive ni compensacion.
        const float sensDb = juce::jlimit(-18.0f, 0.0f, st.sensDb);
        sensSm.setTargetValue(juce::Decibels::decibelsToGain(-sensDb));
        {
            float* io[2] = { buf.getWritePointer(0), numCh > 1 ? buf.getWritePointer(1) : nullptr };
            for (int i = 0; i < n; ++i)
            {
                const float dg = sensSm.getNextValue();
                for (int ch = 0; ch < numCh; ++ch) io[ch][i] *= dg;
            }
        }

        for (int ch = 0; ch < numCh; ++ch)        // nivel que llega al saturador (con signo), para el punto de la curva
        {
            const float* in = buf.getReadPointer(ch); float pk = 0.0f, pv = 0.0f;
            for (int i = 0; i < n; ++i) { const float a = std::fabs(in[i]); if (a > pk) { pk = a; pv = in[i]; } }
            atomicKeepPeak(satSigned[ch], pv);
        }

        // parametros del modelo segun el drive (interpolados entre los puntos medidos) + Bias del usuario
        driveSm.setTargetValue(st.drive); biasSm.setTargetValue(st.bias);
        const float d0 = driveSm.getCurrentValue(); const float d1 = driveSm.skip(n); const float biasNow = biasSm.skip(n);
        float mk0 = 0.0f, mk1 = 0.0f;
        const auto sp0 = sat::interpolate(current->points, current->numPoints, d0, mk0);
        sat::ShapeParams sp1 = sat::interpolate(current->points, current->numPoints, d1, mk1);
        sp1.bb += biasNow * kBiasRange;
        // nivel de la curva que suena (una vez por bloque): se suma al makeup de la rama procesada
        const float trimDb = kVoiceTrimDb[(size_t)juce::jlimit(0, sat::catalog::numVoicings - 1, currentVoicing)];
        // la interfaz publica la curva SIN el headroom (escala de calibracion del motor, no forma de la curva)
        { const float vals[10] = { sp1.g_db, sp1.Lp, sp1.Ln, sp1.p, sp1.bb, sp1.q, sp1.k, sp1.tauA, sp1.tauR, mk1 }; for (int q = 0; q < 10; ++q) cv[q].store(vals[q], std::memory_order_relaxed); }
        // Headroom: escala los techos del waveshaper. + = mas margen (satura mas tarde), - = satura antes.
        const float hrGain = std::pow(10.0f, juce::jlimit(-12.0f, 12.0f, st.headroomDb) / 20.0f);
        sp1.Lp *= hrGain; sp1.Ln *= hrGain;
        if (needPrime)      // primer bloque del modo nuevo (la rama procesada esta en silencio): arranca sin saltos de DC ni de ganancia
        {
            // makeup = calibracion del modo + sensibilidad + trim de nivel de la curva
            // (salta al valor nuevo con la rama en silencio, no se oye el escalon).
            for (int ch = 0; ch < numCh; ++ch) voices[ch].prime(sp1);
            makeupSm.setCurrentAndTargetValue(mk1 + sensDb + trimDb); needPrime = false;
        }
        const float g0 = std::pow(10.0f, sp0.g_db / 20.0f), g1 = std::pow(10.0f, sp1.g_db / 20.0f);

        juce::dsp::AudioBlock<float> block(buf);
        auto* osm = osSet[(size_t)activeStages].main.get();
        auto up = osm != nullptr ? osm->processSamplesUp(block) : block;
        for (int ch = 0; ch < numCh; ++ch)
            voices[ch].process(up.getChannelPointer((size_t)ch), (int)up.getNumSamples(), sp1, g0, g1);
        if (osm != nullptr) osm->processSamplesDown(block);

        // Tone (tilt): se recalcula solo si cambio
        toneSm.setTargetValue(st.toneDb); const float t = toneSm.skip(n);
        if (std::fabs(t - toneApplied) > 0.005f) { for (int ch = 0; ch < 2; ++ch) tilt[ch].set(sr, t); toneApplied = t; }

        // EQ del modo + Tone + calibracion del modo + mezcla + Output
        outSm.setTargetValue(juce::Decibels::decibelsToGain(st.outputDb));
        mixSm.setTargetValue(st.mix);
        makeupSm.setTargetValue(mk1 + sensDb + trimDb);                 // dB (calibracion del modo + sensibilidad + trim de curva)
        float opk[2] = { 0.0f, 0.0f };
        double oenergy[2] = { 0.0, 0.0 };
        for (int i = 0; i < n; ++i)
        {
            const float o = outSm.getNextValue(), m = mixSm.getNextValue();
            const float mkLin = std::pow(10.0f, makeupSm.getNextValue() / 20.0f);
            float fg = 1.0f;                                              // 1 = procesada; 0 = solo seca (durante el cambio de modo)
            if (fadeState == 1) { fg = 0.5f * (1.0f + std::cos(3.14159265f * fadeProg)); fadeProg += fadeStep; if (fadeProg >= 1.0f) { fadeProg = 1.0f; fadeState = 3; } }
            else if (fadeState == 3) { fg = 0.0f; }
            else if (fadeState == 2) { fg = 0.5f * (1.0f - std::cos(3.14159265f * fadeProg)); fadeProg += fadeStep; if (fadeProg >= 1.0f) { fadeProg = 1.0f; fadeState = 0; } }
            const float mf = m * fg;
            for (int ch = 0; ch < numCh; ++ch)
            {
                const float d = dryBuf.getSample(ch, i);
                const float w = tilt[ch].process(eqs[ch].process(buf.getSample(ch, i)));
                const float out = (d * (1.0f - mf) + w * mkLin * mf) * o;
                buf.getWritePointer(ch)[i] = out;
                opk[ch] = std::max(opk[ch], std::fabs(out));
                oenergy[ch] += (double)out * (double)out;
            }
        }

        // ----- Medidor de salida: RMS continuo + pico por bloque (estilo Chimichurri) -----
        for (int ch = 0; ch < numCh; ++ch)
        {
            const float blockRms = (float)std::sqrt(oenergy[ch] / (double)n);
            const float blockRmsDb = blockRms > 0.0f ? juce::Decibels::gainToDecibels(blockRms, -80.0f) : -80.0f;
            const float blockPeakDb = opk[ch] > 0.0f ? juce::Decibels::gainToDecibels(opk[ch], -80.0f) : -80.0f;

            float curRmsDb = outLevelDb[ch].load(std::memory_order_relaxed);
            outLevelDb[ch].store(rmsCoef * curRmsDb + (1.0f - rmsCoef) * blockRmsDb, std::memory_order_relaxed);
            outPeakDb[ch].store(blockPeakDb, std::memory_order_relaxed);
            atomicMax(outPeak[ch], opk[ch]);
        }
    }

    struct OsSet
    {
        std::unique_ptr<juce::dsp::Oversampling<float>> main, dry;
        int latency = 0;
    };
    std::array<OsSet, 4> osSet;                       // 1x, 2x, 4x, 8x (creados en prepare)
    std::atomic<int> requestedStages{ -1 };           // pedido desde los ajustes; -1 = automatico
    sat::Voice voices[2]; sat::EqChain eqs[2]; Tilt tilt[2];
    juce::AudioBuffer<float> dryBuf;
    juce::SmoothedValue<float> driveSm, inSm, outSm, mixSm, makeupSm, toneSm, biasSm, sensSm;
    const sat::Preset* current = nullptr;
    std::atomic<float> inPeak[2], satSigned[2], outPeak[2], cv[10];
    // Medidores continuos (estilo Chimichurri): RMS suavizado exponencial (~300 ms) + pico instantaneo por bloque
    std::atomic<float> inLevelDb[2], inPeakDb[2], outLevelDb[2], outPeakDb[2];
    double sr = 44100.0;
    float toneApplied = 1000.0f;
    int activeStages = 0, pendingStages = -1, currentIdx = -1, wantIdx = -1, fadeState = 0; float fadeProg = 0.0f, fadeStep = 0.01f; bool needPrime = false;
    int currentVoicing = 0, pendingVoicing = 0;      // para el trim de nivel por curva (kVoiceTrimDb)
    int maxBlock = 512, numCh = 2, latency = 0; bool firstBlock = true;
};