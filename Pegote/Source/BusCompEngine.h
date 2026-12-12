// BusCompEngine.h
// Motor de compresion "bus comp" (recreacion medida del bx_townhouse Buss Compressor).
// Sin dependencias de JUCE: se puede usar tal cual dentro del plugin Summing mas adelante.
//
// Estructura (ajustada contra los renders medidos):
//   (opcional) pasa alto del sidechain, 12 dB/oct, solo sobre la senal que entra al detector
//   detector estereo (potencia media de L y R, media onda) con suavizado de ataque
//   -> curva de compresion con RATIOS EXACTOS (2:1, 4:1, 10:1) y knee ajustable (0 = knee duro)
//   -> reduccion de ganancia con ataque instantaneo y release exponencial en dB
//      (release "auto": dos ramas, una rapida y una lenta; el riel lento se adapta a la senal, ver updateAutoRelease)
//   -> color opcional: saturacion estatica minima + leve caida de agudos
//   -> makeup. Con makeup 0 y sin compresion la ganancia es unitaria (0 dB).
#pragma once
#include <algorithm>
#include <cmath>

namespace buscomp
{
    class Compressor
    {
    public:
        // indices: ratio 0=2:1 1=4:1 2=10:1 | attack 0..5 = .1 .3 1 3 10 30 ms | release 0..3 = .1 .3 .6 1.2 s, 4 = auto
        void prepare(double sampleRate)
        {
            fs = sampleRate;
            updateCoefficients();
            updateShelf();
            updateScHpf();
            reset();
        }

        void reset()
        {
            det = 0.0; detO = 0.0; g1 = 0.0; g2 = 0.0; tLp = 0.0; grNow = 0.0f; tSmoothInit = false;
            pkH = 0.0; avgL = 0.0; dens = 1.0; speed = 1.0; quietMs = 0.0; ctlCount = 0;     // release auto: arranca en "denso" (= valor calibrado)
            for (int c = 0; c < 2; ++c) { dcX[c] = dcY[c] = 0.0; z1[c] = z2[c] = 0.0; scZ1[c] = scZ2[c] = 0.0; }
            wet = compIn ? 1.0 : 0.0;
        }

        void setParameters(float thresholdDb, int ratioIdx, int attackIdx, int releaseIdx,
            float makeupDb, bool compInOn, bool colorOn, float kneeWidthDb, float scHpfHz = 0.0f)
        {
            thrDb = thresholdDb;
            kneeDb = kneeWidthDb < 0.0f ? 0.0f : (kneeWidthDb > 24.0f ? 24.0f : kneeWidthDb);
            ratioIdx = clampi(ratioIdx, 0, 2);
            attackIdx = clampi(attackIdx, 0, 5);
            releaseIdx = clampi(releaseIdx, 0, 4);
            if (ratioIdx != ratio || attackIdx != attack || releaseIdx != release)
            {
                ratio = ratioIdx; attack = attackIdx; release = releaseIdx;
                updateCoefficients();
            }
            makeupLin = (float)std::pow(10.0, makeupDb / 20.0);
            compIn = compInOn;
            color = colorOn;

            // pasa alto del sidechain (< 1 Hz = apagado)
            const float scF = scHpfHz < 1.0f ? 0.0f : (scHpfHz > 1000.0f ? 1000.0f : scHpfHz);
            if (scF != scFreq) { scFreq = scF; updateScHpf(); }
        }

        // Procesa un frame estereo in-place. Devuelve la reduccion de ganancia en dB (>= 0).
        inline float processFrame(float& l, float& r)
        {
            const double dryL = l, dryR = r;

            // --- detector (media onda, suma de potencias de ambos canales) ---
            // el filtro del sidechain solo toca lo que ve el detector: la senal que se comprime (dryL/dryR) queda intacta
            const double sl = scOn ? scStage(dryL, 0) : dryL;
            const double sr = scOn ? scStage(dryR, 1) : dryR;
            const double pl = sl > 0.0 ? sl : 0.0;
            const double pr = sr > 0.0 ? sr : 0.0;
            const double u = detComp * std::sqrt(0.5 * (pl * pl + pr * pr));   // potencia media: una senal dual-mono lee su nivel real (sin +3 dB)
            // detector de NIVEL: ataque fijo y rapido, para que el attack de la perilla no cambie cuanto se comprime en estado estable
            det += (u > det ? aAttDet : aDetRel) * (u - det);
            // detector "lento" (su ataque sigue a la perilla): solo alimenta el rizado que da la distorsion en graves
            detO += (u > detO ? aAttRip : aDetRel) * (u - detO);

            // --- curva de compresion (ratio exacto, knee ajustable) ---
            const double tTarget = (double)thrDb + thrOffsetDb[ratio];   // umbral en dBFS reales (perilla) + ajuste por ratio
            if (!tSmoothInit) { tSmooth = tTarget; kSmooth = kneeDb; tSmoothInit = true; }
            tSmooth += aThrSmooth * (tTarget - tSmooth);
            kSmooth += aThrSmooth * ((double)kneeDb - kSmooth);       // el knee se suaviza igual que el umbral (sin saltos)
            // --- release auto adaptativo (solo el riel lento; el attack no se toca) ---
            if (release == 4)
            {
                pkH += (det > pkH ? 1.0 : aWin) * (det - pkH);        // pico retenido (sube al instante, cae con la ventana)
                avgL += aWin * (det - avgL);                            // nivel medio
                if (++ctlCount >= ctlN) { ctlCount = 0; updateAutoRelease(); }
            }

            const double s = lawS[ratio];
            const double tgt  = gainReductionDb(20.0 * std::log10(det  + 1.0e-9) - tSmooth, s, kSmooth);
            const double tgtR = gainReductionDb(20.0 * std::log10(detO + 1.0e-9) - tSmooth, s, kSmooth);

            // --- attack y release en el dominio de dB: constantes de tiempo (63 %) iguales a las etiquetas de la perilla ---
            g1 += (tgt > g1 ? aAtt : aRel1) * (tgt - g1);
            double gr = g1;
            if (release == 4)
            {
                g2 += (tgt > g2 ? aAtt : aRel2) * (tgt - g2);
                gr = autoW * g1 + (1.0 - autoW) * g2;
            }
            // rizado del detector que atraviesa la reduccion de ganancia (da la distorsion en graves)
            // (acotado en +-rippleMaxDb: pasa el rizado de audio pero no el escalon del onset, que si no pisaria el tiempo de attack)
            tLp += aLp * (tgtR - tLp);
            gr += kappa * std::clamp(tgtR - tLp, -rippleMaxDb, rippleMaxDb);

            const double gain = std::exp(-gr * 0.11512925464970229);   // 10^(-gr/20)
            double yl = dryL * gain, yr = dryR * gain;

            // --- color (saturacion minima + caida de agudos) ---
            if (color)
            {
                yl = colorStage(yl, 0);
                yr = colorStage(yr, 1);
            }
            yl *= makeupLin; yr *= makeupLin;

            // --- Comp In / bypass con fundido corto ---
            wet += aWet * ((compIn ? 1.0 : 0.0) - wet);
            l = (float)(dryL + wet * (yl - dryL));
            r = (float)(dryR + wet * (yr - dryR));

            grNow = (float)(gr * wet);
            return grNow;
        }

        float getGainReductionDb() const { return grNow; }

        // Mezcla paralela (dry/wet) en dB, para dibujarla en la curva: salida = (1-mix)*entrada + mix*comprimida, sumadas en
        // lineal. mix en 0..1. Con mix = 1 devuelve la curva comprimida tal cual.
        static float parallelMixDb(float inDb, float compressedDb, float mix) noexcept
        {
            if (mix >= 0.9999f) return compressedDb;
            mix = mix < 0.0f ? 0.0f : mix;
            const double gDry = std::pow(10.0, (double)inDb / 20.0), gWet = std::pow(10.0, (double)compressedDb / 20.0);
            const double g = (1.0 - (double)mix) * gDry + (double)mix * gWet;
            return g > 1.0e-6 ? (float)(20.0 * std::log10(g)) : -120.0f;
        }

        // Curva ESTATICA para dibujarla en la interfaz (ASTransferCurve): dBFS de entrada -> dBFS de salida.
        // Usa la misma ley que processFrame (umbral por perilla + ratio, pendiente y knee medidos) pero sin
        // dinamica (ataque/release) ni color. Incluye makeup. Pura y barata: se puede llamar desde el hilo de la UI.
        static float staticOutputDb(float inDb, float thresholdDb, int ratioIdx, float makeupDb, float kneeWidthDb) noexcept
        {
            ratioIdx = clampi(ratioIdx, 0, 2);
            const double T = (double)thresholdDb + thrOffsetDb[ratioIdx];
            const double W = kneeWidthDb < 0.0f ? 0.0 : (kneeWidthDb > 24.0f ? 24.0 : (double)kneeWidthDb);
            const double gr = gainReductionDb((double)inDb - T, lawS[ratioIdx], W);
            return (float)((double)inDb - gr + (double)makeupDb);
        }

    private:
        static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

        // Reduccion de ganancia (dB, >= 0) para d = nivel - umbral (dB). s = 1 - 1/ratio, W = ancho del knee en dB.
        // W = 0 -> knee duro. Con knee, la curva es cuadratica entre -W/2 y +W/2 y por encima de +W/2 la pendiente es exacta.
        static inline double gainReductionDb(double d, double s, double W) noexcept
        {
            if (W < 1.0e-3) return d > 0.0 ? s * d : 0.0;
            const double h = W * 0.5;
            if (d >= h)  return s * d;
            if (d > -h) { const double q = d + h; return s * q * q / (2.0 * W); }
            return 0.0;
        }
        double coef(double ms) const { return 1.0 - std::exp(-1.0 / (fs * ms * 0.001)); }

        void updateCoefficients()
        {
            aAttDet = coef(detAttMs);
            aAttRip = coef(attMs[attack]);
            aAtt = coef(attTauMs[attack]);
            if (release == 4) { aDetRel = coef(autoDetMs); aRel1 = coef(autoT1Ms); aRel2 = coef(autoT2Ms); }
            else { aDetRel = coef(detRelMs[release]); aRel1 = aRel2 = coef(relTauMs[release]); }
            aThrSmooth = coef(30.0);
            aLp = coef(2.0);
            kappa = kappaTbl[attack];
            aWet = coef(8.0);

            // release auto adaptativo: ventana del indicador, tasa de control (~1 ms) y suavizados
            aWin = coef(autoWinMs);
            ctlN = std::max(1, (int)std::lround(fs * autoCtlMs * 0.001));
            tickMs = 1000.0 * (double)ctlN / fs;
            aDens = 1.0 - std::exp(-tickMs / autoSmoothMs);
            aSpeed = 1.0 - std::exp(-tickMs / autoSpeedSmoothMs);
            lnT2Lo = std::log(autoT2MinMs);
            lnT2Hi = std::log(autoT2Ms);
        }

        // Release AUTO adaptativo. Se llama cada ~1 ms (tasa de control). Solo cambia aRel2 (riel lento): el attack y el riel rapido no se tocan.
        //  - Indicador de cresta = pico retenido / nivel medio del detector (ventana ~0.5 s). El detector ya viene despues del SC-HPF,
        //    asi que los subgraves filtrados no cuentan. Cresta alta (golpes aislados) -> release corto; baja (denso) -> el calibrado.
        //  - Pausas: si el nivel queda muy por debajo del umbral un rato, el release se acelera (la GR no queda retenida).
        //  - El indicador y la aceleracion se suavizan: la constante de tiempo nunca salta entre muestras.
        void updateAutoRelease()
        {
            const double crestDb = 20.0 * std::log10((pkH + 1.0e-9) / (avgL + 1.0e-9));
            const double denseTarget = 1.0 - std::clamp((crestDb - autoCrestLoDb) / (autoCrestHiDb - autoCrestLoDb), 0.0, 1.0);
            dens += aDens * (denseTarget - dens);

            const double levelDb = 20.0 * std::log10(det + 1.0e-9);
            quietMs = levelDb < tSmooth - autoQuietDb ? quietMs + tickMs : 0.0;
            speed += aSpeed * ((quietMs >= autoQuietMs ? autoQuietSpeed : 1.0) - speed);

            const double tau2 = std::exp(lnT2Lo + dens * (lnT2Hi - lnT2Lo)) / speed;    // interpolado en escala logaritmica
            aRel2 = coef(tau2);
        }

        // High-shelf RBJ (f0 = 12.1 kHz, -0.554 dB): deja -0.5 dB en 16 kHz
        void updateShelf()
        {
            const double f0 = 12114.0, G = -0.554, S = 1.0;
            const double A = std::pow(10.0, G / 40.0), w0 = 2.0 * 3.14159265358979323846 * f0 / fs;
            const double cw = std::cos(w0), sw = std::sin(w0);
            const double al = sw / 2.0 * std::sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
            const double b0 = A * ((A + 1) + (A - 1) * cw + 2 * std::sqrt(A) * al);
            const double b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            const double b2 = A * ((A + 1) + (A - 1) * cw - 2 * std::sqrt(A) * al);
            const double a0 = (A + 1) - (A - 1) * cw + 2 * std::sqrt(A) * al;
            const double a1 = 2 * ((A - 1) - (A + 1) * cw);
            const double a2 = (A + 1) - (A - 1) * cw - 2 * std::sqrt(A) * al;
            sb0 = b0 / a0; sb1 = b1 / a0; sb2 = b2 / a0; sa1 = a1 / a0; sa2 = a2 / a0;
        }

        // Pasa alto Butterworth de 12 dB/oct (biquad RBJ, Q = 1/raiz(2)) para la senal del detector. scFreq < 1 = apagado.
        void updateScHpf()
        {
            scOn = scFreq >= 1.0f;
            if (!scOn) { for (int c = 0; c < 2; ++c) scZ1[c] = scZ2[c] = 0.0; return; }
            const double f0 = std::min((double)scFreq, fs * 0.45);
            const double w0 = 2.0 * 3.14159265358979323846 * f0 / fs;
            const double cw = std::cos(w0), al = std::sin(w0) / (2.0 * 0.70710678118654752);
            const double a0 = 1.0 + al;
            scB0 = (1.0 + cw) * 0.5 / a0; scB1 = -(1.0 + cw) / a0; scB2 = scB0;
            scA1 = -2.0 * cw / a0;        scA2 = (1.0 - al) / a0;
        }

        inline double scStage(double x, int ch)
        {
            const double o = scB0 * x + scZ1[ch];                     // forma transpuesta II
            scZ1[ch] = scB1 * x - scA1 * o + scZ2[ch];
            scZ2[ch] = scB2 * x - scA2 * o;
            return o;
        }

        inline double colorStage(double x, int ch)
        {
            double y = x + 1.25e-3 * x * x + 7.7e-4 * x * x * x;     // saturacion estatica medida
            const double dc = y - dcX[ch] + 0.9993 * dcY[ch];         // bloquea el DC del termino cuadratico
            dcX[ch] = y; dcY[ch] = dc;
            const double o = sb0 * dc + z1[ch];                       // shelf (forma transpuesta II)
            z1[ch] = sb1 * dc - sa1 * o + z2[ch];
            z2[ch] = sb2 * dc - sa2 * o;
            return o;
        }

        // ---- parametros medidos ----
        // umbral: la perilla esta en dBFS reales (misma escala para los tres ratios). Referencia: con threshold -24 dBFS, attack .1,
        // release .1, ratio 2:1, knee 0 y un seno de 1 kHz de -18 dBFS (pico), la reduccion de ganancia es de 3 dB (6 dB sobre el umbral * 0.5).
        // ajuste fino del detector (ataque 0.05 ms, release 24 ms): fija la lectura para que la GR medida en el punto de referencia sea 3.00 dB
        static constexpr double detComp = 1.0174;
        // pendiente de la reduccion de ganancia = 1 - 1/ratio  ->  ratios EXACTOS 2:1, 4:1, 10:1
        static constexpr double lawS[3] = { 1.0 - 1.0 / 2.0, 1.0 - 1.0 / 4.0, 1.0 - 1.0 / 10.0 };
        // Ajuste del umbral por ratio (dB, se suma al de la perilla). En la referencia, al subir el ratio el umbral sube: la reduccion en 0 dBFS
        // queda casi igual (~13 dB) en los tres ratios. Medido con la perilla en la posicion que da 3 dB de GR a -18 dBFS en 2:1:
        // 2:1 -> umbral efectivo -24 (calibracion), 4:1 -> -17.6, 10:1 -> -14.8. Si al mover la perilla el desfase cambia, ajustar aca.
        static constexpr double thrOffsetDb[3] = { 0.0, 6.4, 9.2 };
        // ataque del detector de rizado (solo da forma a la distorsion en graves), por posicion de attack
        static constexpr double attMs[6] = { 0.05, 0.1371360336925254, 0.4299720537092068, 1.2522723923156773, 3.387693967987529, 9.989318988519216 };
        static constexpr double detRelMs[4] = { 23.958258476788902, 28.187721820721087, 34.628016223250036, 53.44794193562397 };
        // constantes de tiempo de la reduccion de ganancia (calibradas para que el tiempo medido al 63 % sea igual a la etiqueta)
        // (con rafaga de 1 kHz, 4:1, ~15 dB de GR a 48 kHz; los valores salen de calibrar contra las etiquetas .1/.3/1/3/10/30 ms y .1/.3/.6/1.2 s)
        static constexpr double attTauMs[6] = { 0.0999, 0.3332, 1.1145, 3.6244, 11.0002, 30.0936 };
        static constexpr double relTauMs[4] = { 71.007, 267.330, 560.063, 1138.234 };
        static constexpr double detAttMs = 0.05;                       // ataque del detector de nivel (fijo)
        static constexpr double rippleMaxDb = 2.0;                    // tope del rizado que atraviesa la reduccion de ganancia
        // fraccion del rizado del detector que pasa a la reduccion de ganancia (distorsion por modulacion), segun attack
        static constexpr double kappaTbl[6] = { 0.86, 0.80, 0.72, 0.65, 0.63, 0.34 };
        static constexpr double autoW = 0.3027809089306156, autoT1Ms = 3.000000000549118, autoT2Ms = 4208.622383633938, autoDetMs = 53.369995589262544;

        // ---- release auto ADAPTATIVO: solo mueve la constante del riel lento (autoT2). Ajustes a oido / midiendo ----
        // El extremo "denso/sostenido" es el valor calibrado (autoT2Ms): con una senal sostenida (como la rafaga de calibracion) suena igual que antes.
        static constexpr double autoT2MinMs = 450.0;                  // extremo "picudo/espaciado": release lento mas corto
        static constexpr double autoWinMs = 500.0;                    // ventana del indicador de cresta (pico retenido / nivel medio)
        static constexpr double autoCrestLoDb = 3.0;                  // cresta <= 3 dB  -> denso (release calibrado)
        static constexpr double autoCrestHiDb = 12.0;                 // cresta >= 12 dB -> picudo (release corto)
        static constexpr double autoSmoothMs = 150.0;                 // suavizado del indicador (nunca salta de golpe)
        static constexpr double autoCtlMs = 1.0;                      // el release se recalcula cada ~1 ms (no por muestra)
        // pausas: nivel del detector por debajo de (umbral - autoQuietDb) durante autoQuietMs -> release autoQuietSpeed veces mas rapido
        static constexpr double autoQuietDb = 12.0, autoQuietMs = 100.0, autoQuietSpeed = 4.0, autoSpeedSmoothMs = 30.0;

        double fs = 48000.0;
        int ratio = 0, attack = 5, release = 0;
        float thrDb = -24.0f, makeupLin = 1.0f, kneeDb = 0.0f;
        bool compIn = true, color = true;
        double aAtt = 0, aAttDet = 0, aAttRip = 0, aDetRel = 0, aRel1 = 0, aRel2 = 0, aThrSmooth = 0, aWet = 0, aLp = 0, kappa = 0;
        double det = 0, detO = 0, g1 = 0, g2 = 0, tLp = 0, tSmooth = 0, kSmooth = 0, wet = 1.0;
        bool tSmoothInit = false;
        // release auto adaptativo
        double pkH = 0, avgL = 0, dens = 1.0, speed = 1.0, quietMs = 0.0;
        double aWin = 0, aDens = 0, aSpeed = 0, tickMs = 1.0, lnT2Lo = 0, lnT2Hi = 0;
        int ctlCount = 0, ctlN = 48;
        float grNow = 0.0f;
        double dcX[2] = { 0, 0 }, dcY[2] = { 0, 0 }, z1[2] = { 0, 0 }, z2[2] = { 0, 0 };
        double sb0 = 1, sb1 = 0, sb2 = 0, sa1 = 0, sa2 = 0;
        // pasa alto del sidechain
        bool scOn = false; float scFreq = 0.0f;
        double scB0 = 1, scB1 = 0, scB2 = 0, scA1 = 0, scA2 = 0, scZ1[2] = { 0, 0 }, scZ2[2] = { 0, 0 };
    };
} // namespace buscomp