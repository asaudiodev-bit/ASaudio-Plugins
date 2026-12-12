#pragma once
// Tipos de datos de los presets (sin dependencias de JUCE)
namespace sat
{
    struct Point            // un punto medido del knob de drive
    {
        float drive;        // posicion normalizada 0..1
        float g_db, Lp, Ln, p, bb, q, k, tauA, tauR;   // parametros del modelo
        float makeup_db;    // compensacion de nivel (auto gain)
    };

    struct EqParams         // cascada de 7 biquads (hp, lp, lp, low shelf, high shelf, 2 peaking)
    {
        float hp_f, hp_Q, lp1_f, lp1_Q, lp2_f, lp2_Q, ls_f, ls_g, hs_f, hs_g, pk1_f, pk1_g, pk1_Q, pk2_f, pk2_g, pk2_Q;
    };

    struct Preset
    {
        const Point* points;
        int numPoints;
        EqParams eq;
        bool hasPre;        // pre-enfasis / de-enfasis (cinta)
        float preF, preG;
        bool extrapolated;  // el rango de drive se extrapolo (no medido)
    };
}
