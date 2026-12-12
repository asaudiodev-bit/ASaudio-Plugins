#pragma once
#include <cmath>
// Biquad RBJ (mismas formulas que el prototipo de Python). Forma directa II transpuesta.
namespace sat
{
    class Biquad
    {
    public:
        enum Kind { Bypass, HP, LP, Peak, LowShelf, HighShelf };

        void set (Kind kind, double fs, double f0, double Q, double gainDb)
        {
            if (kind == Bypass || f0 >= 0.49 * fs) { bypass = true; reset(); return; }
            bypass = false;
            const double w = 2.0 * 3.14159265358979323846 * f0 / fs, c = std::cos (w), s = std::sin (w);
            const double al = s / (2.0 * Q), A = std::pow (10.0, gainDb / 40.0);
            double B0, B1, B2, A0, A1, A2;
            switch (kind)
            {
                case HP:   B0 = (1 + c) / 2; B1 = -(1 + c); B2 = (1 + c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
                case LP:   B0 = (1 - c) / 2; B1 = 1 - c;    B2 = (1 - c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
                case Peak: B0 = 1 + al * A; B1 = -2 * c; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * c; A2 = 1 - al / A; break;
                case LowShelf:
                {
                    const double t = 2 * std::sqrt (A) * al;
                    B0 = A * ((A + 1) - (A - 1) * c + t);  B1 = 2 * A * ((A - 1) - (A + 1) * c);  B2 = A * ((A + 1) - (A - 1) * c - t);
                    A0 = (A + 1) + (A - 1) * c + t;        A1 = -2 * ((A - 1) + (A + 1) * c);     A2 = (A + 1) + (A - 1) * c - t;
                    break;
                }
                default: // HighShelf
                {
                    const double t = 2 * std::sqrt (A) * al;
                    B0 = A * ((A + 1) + (A - 1) * c + t);  B1 = -2 * A * ((A - 1) + (A + 1) * c); B2 = A * ((A + 1) + (A - 1) * c - t);
                    A0 = (A + 1) - (A - 1) * c + t;        A1 = 2 * ((A - 1) - (A + 1) * c);      A2 = (A + 1) - (A - 1) * c - t;
                    break;
                }
            }
            b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
        }

        void reset() { z1 = z2 = 0; }

        inline float process (float x) noexcept
        {
            if (bypass) return x;
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return (float) y;
        }

    private:
        bool bypass = true;
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    };
}
