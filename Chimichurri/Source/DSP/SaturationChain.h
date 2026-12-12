/*
    SaturationChain.h - cadena de procesado por canal del proyecto Chimirriqui.

    Orden de la cadena:

        entrada -> Low Cut -> (sobremuestreo) -> Shaper -> DC block -> Tilt

    El sobremuestreo lo gestiona el procesador, porque es una operacion de
    bloque; esta clase agrupa todo lo que es por muestra y por canal.
*/

#pragma once

#include "Filters.h"
#include "Shaper.h"

namespace chimirriqui
{

    class SaturationChain
    {
    public:
        void prepare(double sampleRate) noexcept
        {
            lowCut.prepare(sampleRate);
            lowCut.setCutoff(20.0f);

            dc.setCutoff(5.0f, sampleRate);
            dc.reset();

            tilt.prepare(sampleRate);
            tilt.setTilt(0.0f);

            shaper.prepare(sampleRate);
            shaper.reset();
        }

        void setMode(Mode mode) noexcept { shaper.setMode(mode); }
        void setCharacter(float character) noexcept { shaper.setCharacter(character); }
        void setInternalRate(double rate) noexcept { shaper.setInternalRate(rate); }

        /** Ganancia lineal total que recibe el shaper (drive * headroom previo).
            El shaper la usa para que el sesgo de cada modo acompane al drive. */
        void setDrive(float linearGain) noexcept { shaper.setDrive(linearGain); }
        void setLowCut(float hz) noexcept { lowCut.setCutoff(hz); }
        void setTilt(float toneDb) noexcept { tilt.setTilt(toneDb); }

        /** Etapa previa al sobremuestreo: filtro de graves. */
        float preShape(float x) noexcept { return lowCut.process(x); }

        /** Etapa de saturacion, a la frecuencia efectiva de trabajo. */
        float shape(float x) noexcept { return shaper.process(x); }

        /** Etapa posterior: elimina continua y aplica el tilt. */
        float postShape(float x) noexcept
        {
            return tilt.process(dc.process(x));
        }

        void reset() noexcept
        {
            lowCut.reset();
            dc.reset();
            tilt.reset();
            shaper.reset();
        }

    private:
        LowCutFilter lowCut;
        DcBlocker2 dc;
        TiltFilter tilt;
        Shaper shaper;
    };

} // namespace chimirriqui