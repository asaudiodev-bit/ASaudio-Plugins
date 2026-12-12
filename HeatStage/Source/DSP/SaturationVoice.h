#pragma once
#include <cmath>
#include <algorithm>
#include "Biquad.h"
#include "PresetTypes.h"

// Motor de saturacion de un canal (sin dependencias de JUCE).
//   x -> [pre-enfasis] -> ganancia -> + bias (fijo + dinamico) -> waveshaper asimetrico -> + q*y^2
//     -> pasa-altos DC (20 Hz) -> [de-enfasis] -> y
// Corre a la frecuencia sobremuestreada.
namespace sat
{
    struct ShapeParams { float g_db, Lp, Ln, p, bb, q, k, tauA, tauR; };

    inline float shaper(float u, float Lp, float Ln, float p) noexcept
    {
        const float L = u >= 0.0f ? Lp : Ln;
        const float r = std::fabs(u) / L;
        float d;
        if (p == 2.0f)       d = std::sqrt(1.0f + r * r);
        else if (r <= 1.0f)  d = std::pow(1.0f + std::pow(r, p), 1.0f / p);
        else                 d = r * std::pow(1.0f + std::pow(1.0f / r, p), 1.0f / p);   // evita overflow
        return u / d;
    }

    // Curva de transferencia estatica del modelo (la misma que usa el motor): y = nl(g*x + b0) - nl(b0)
    inline float staticCurve(const ShapeParams& sp, float x) noexcept
    {
        const float g = std::pow(10.0f, sp.g_db / 20.0f), b0 = sp.bb * std::min(sp.Lp, sp.Ln);
        auto nl = [&](float u) { const float y = shaper(u, sp.Lp, sp.Ln, sp.p); return y + sp.q * y * y; };
        return nl(g * x + b0) - nl(b0);
    }

    // Curva de transferencia para la interfaz: entrada -> salida en unidades lineales.
    //   compGainLin: compensacion de nivel del Gain Comp (makeup de la tabla + trim real) como ganancia lineal.
    // Usa la MISMA funcion que el motor (staticCurve). Lista para ASTransferCurve (perfil saturation, escala lineal).
    inline float curveOut(const ShapeParams& sp, float compGainLin, float x) noexcept
    {
        return staticCurve(sp, x) * compGainLin;
    }

    // interpolacion de los puntos medidos segun la posicion del knob (0..1)
    inline ShapeParams interpolate(const Point* pts, int n, float d, float& makeupDb) noexcept
    {
        d = std::min(std::max(d, 0.0f), 1.0f);
        int i = 0;
        while (i < n - 2 && d > pts[i + 1].drive) ++i;
        const Point& a = pts[i]; const Point& b = pts[std::min(i + 1, n - 1)];
        const float span = b.drive - a.drive;
        const float t = span > 1.0e-6f ? std::min(std::max((d - a.drive) / span, 0.0f), 1.0f) : 0.0f;
        // suavizado tipo "smoothstep" para evitar quiebres en los puntos medidos
        const float s = t * t * (3.0f - 2.0f * t);
        auto lin = [&](float x, float y) { return x + (y - x) * s; };
        auto lg = [&](float x, float y) { return std::exp(std::log(x) + (std::log(y) - std::log(x)) * s); };
        ShapeParams r;
        r.g_db = lin(a.g_db, b.g_db); r.Lp = lg(a.Lp, b.Lp); r.Ln = lg(a.Ln, b.Ln); r.p = lin(a.p, b.p);
        r.bb = lin(a.bb, b.bb); r.q = lin(a.q, b.q); r.k = lin(a.k, b.k);
        r.tauA = lg(a.tauA, b.tauA); r.tauR = lg(a.tauR, b.tauR);
        makeupDb = lin(a.makeup_db, b.makeup_db);
        return r;
    }

    class Voice
    {
    public:
        void prepare(double osSampleRate)
        {
            fs = osSampleRate;
            blockLen = std::max(1, (int)std::lround(fs / 1000.0));
            hpfA = (float)(1.0 / (1.0 + 2.0 * 3.14159265358979323846 * 20.0 / fs));
            biasSmooth = (float)(1.0 - std::exp(-1.0 / (0.0005 * fs)));      // 0.5 ms
            reset();
        }

        void setPre(bool enabled, float f, float G)
        {
            hasPre = enabled;
            if (enabled) { pre.set(Biquad::HighShelf, fs, f, 0.707, G); de.set(Biquad::HighShelf, fs, f, 0.707, -G); }
            reset();
        }

        // arranque sin salto de DC: deja el pasa-altos como si ya estuviera en regimen con entrada cero
        void prime(const ShapeParams& sp) noexcept
        {
            const float b0 = sp.bb * std::min(sp.Lp, sp.Ln);
            float y0 = shaper(b0, sp.Lp, sp.Ln, sp.p); y0 += sp.q * y0 * y0;
            hx = y0; hy = 0.0f;
        }

        void reset()
        {
            pre.reset(); de.reset(); hx = hy = 0; env = 0; blockMax = 0; cnt = 0; bTarget = 0; bSm = 0;
        }

        // gLin0 -> gLin1: rampa de ganancia lineal a lo largo del bloque
        void process(float* x, int n, const ShapeParams& sp, float gLin0, float gLin1) noexcept
        {
            const float Lm = std::min(sp.Lp, sp.Ln), b0 = sp.bb * Lm;
            const bool dyn = sp.k > 0.0f;
            const float aa = 1.0f - std::exp(-1.0f / std::max(sp.tauA, 0.01f)), ar = 1.0f - std::exp(-1.0f / std::max(sp.tauR, 0.1f));
            const float step = n > 0 ? (gLin1 - gLin0) / (float)n : 0.0f;
            float g = gLin0;
            for (int i = 0; i < n; ++i, g += step)
            {
                float v = x[i];
                if (hasPre) v = pre.process(v);
                const float u = g * v;
                float b = b0;
                if (dyn)
                {
                    const float a = std::fabs(u);
                    blockMax = std::max(blockMax, a);
                    if (++cnt >= blockLen)
                    {
                        cnt = 0;
                        env += ((blockMax > env) ? aa : ar) * (blockMax - env);
                        blockMax = 0;
                        bTarget = -sp.k * Lm * std::log1p(env / Lm);
                    }
                    bSm += biasSmooth * (bTarget - bSm);
                    b += bSm;
                }
                float y = shaper(u + b, sp.Lp, sp.Ln, sp.p);
                y += sp.q * y * y;
                const float yh = hpfA * (hy + y - hx);      // pasa-altos de 20 Hz (quita DC)
                hx = y; hy = yh;
                x[i] = hasPre ? de.process(yh) : yh;
            }
        }

    private:
        double fs = 48000.0;
        int blockLen = 48, cnt = 0;
        float hpfA = 0.99f, biasSmooth = 0.01f;
        float hx = 0, hy = 0, env = 0, blockMax = 0, bTarget = 0, bSm = 0;
        bool hasPre = false;
        Biquad pre, de;
    };

    // EQ de 7 secciones a la frecuencia del host
    class EqChain
    {
    public:
        void set(const EqParams& e, double fs)
        {
            s[0].set(Biquad::HP, fs, e.hp_f, e.hp_Q, 0);   s[1].set(Biquad::LP, fs, e.lp1_f, e.lp1_Q, 0);
            s[2].set(Biquad::LP, fs, e.lp2_f, e.lp2_Q, 0);  s[3].set(Biquad::LowShelf, fs, e.ls_f, 0.707, e.ls_g);
            s[4].set(Biquad::HighShelf, fs, e.hs_f, 0.707, e.hs_g);
            s[5].set(Biquad::Peak, fs, e.pk1_f, e.pk1_Q, e.pk1_g); s[6].set(Biquad::Peak, fs, e.pk2_f, e.pk2_Q, e.pk2_g);
        }
        void reset() { for (auto& b : s) b.reset(); }
        inline float process(float x) noexcept { for (auto& b : s) x = b.process(x); return x; }
    private:
        Biquad s[7];
    };
}