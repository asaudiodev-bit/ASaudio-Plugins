/*
    Shaper.h - curvas de saturacion de caracter del proyecto Chimirriqui.

    Cada modo usa una topologia distinta (no solo distinta cantidad de
    distorsion), buscando un perfil armonico propio:

        Tape     simetrico muy suave, armonicos impares de orden bajo, perdida de
                 agudos y una asimetria minima (2do armonico apenas audible).
        Console  transistor con asimetria moderada: 2do armonico claro, 3ro/4to
                 presentes, graves con algo de peso de transformador.
        Tube     triodo con mucho sesgo: 2do armonico dominante sobre el 3ro.
        Pentode  rodilla dura en dos etapas: 3ro/5to/7mo dominantes, poco 2do.
        Iron     nucleo magnetico: 3ro a bajo nivel y 2do que crece con el nivel
                 (la asimetria depende de la excitacion, no es fija).

    El parametro Character mueve el punto de operacion (sesgo o dureza) de cada
    curva. No hay tablas ni coeficientes copiados de ningun producto: las
    funciones son propias y se pueden medir con harmonics.cpp.

    CARACTER DEPENDIENTE DE LA FRECUENCIA Y DE LA DINAMICA
    -----------------------------------------------------
    Una curva estatica sola solo cambia el balance par/impar. Para que los modos
    suenen distintos de verdad, cada uno rodea su curva con un par de shelves
    (pre-enfasis antes de saturar, de-enfasis despues) y la valvula suma un sag:

        Perejil   agudos con pre-enfasis: los agudos se comprimen/saturan antes
                  (cinta), mas un pequeno bump de graves.
        Orégano   graves con un leve pre-enfasis: algo mas de cuerpo.
        Pimenton  graves con pre-enfasis fuerte: satura mas cuanto mas grave es la
                  nota (flujo del nucleo del transformador).
        Ajo       sesgo y ganancia que siguen la envolvente (sag de la fuente):
                  mas 2do armonico y algo de compresion con el nivel sostenido.
        Aji       medios-agudos con pre-enfasis fuerte y de-enfasis parcial: la
                  rodilla dura muerde mas fuerte y queda un plus de presencia.

    En pequena senal el par pre/de-enfasis es plano (salvo el plus de presencia
    del pentodo), asi que el cambio se oye cuando la senal satura.

    SESGO QUE ACOMPANA AL DRIVE (SAL)
    ---------------------------------
    El sesgo de cada curva esta definido para una senal de nivel "normal". Si
    solo se sube la ganancia de entrada, el sesgo queda chico frente a la senal
    y la curva se vuelve simetrica: todos los modos terminan como una onda
    cuadrada con los mismos armonicos (H3 -9.5 dBc, H5 -14 dBc, ...).
    Para que cada modo conserve su caracter, el sesgo crece con la ganancia
    que le llega al shaper (setDrive). Por debajo de 0 dB de ganancia no se
    toca nada: la curva es identica a la de antes.
*/

#pragma once

#include "Filters.h"

namespace chimirriqui
{

    enum class Mode
    {
        tape = 0,   // Perejil
        console,    // Oregano
        iron,       // Pimenton
        tube,       // Ajo
        pentode     // Aji
    };

    class Shaper
    {
    public:
        void prepare(double sampleRate) noexcept
        {
            internalRate = sampleRate;
            hfLoss.setCutoff(9000.0f, internalRate);
            updateModeFilters();
            updateDriveSmoothing();
            reset();
        }

        void setMode(Mode newMode) noexcept
        {
            if (newMode != mode)
            {
                mode = newMode;
                updateModeFilters();
                reset();
            }
        }

        void setCharacter(float newCharacter) noexcept
        {
            character = hfLimit(newCharacter, -1.0f, 1.0f);
            refreshRestOffset();
        }

        /** Ganancia lineal total que recibe el shaper (drive * headroom previo).
            Se llama una vez por bloque; el sesgo se suaviza solo para que mover
            el knob no genere clicks. Con ganancia <= 1 (0 dB) no hay efecto. */
        void setDrive(float linearGain) noexcept
        {
            const auto g = linearGain > 1.0f ? linearGain : 1.0f;
            driveExcessTarget = std::pow(g, kDriveBiasExponent) - 1.0f;
        }

        /** La frecuencia de los filtros internos depende de la frecuencia de
            muestreo efectiva (que se multiplica al sobremuestrear). */
        void setInternalRate(double effectiveSampleRate) noexcept
        {
            if (effectiveSampleRate != internalRate)
            {
                internalRate = effectiveSampleRate;
                hfLoss.setCutoff(9000.0f, internalRate);
                updateModeFilters();
                updateDriveSmoothing();
            }
        }

        void reset() noexcept
        {
            hfLoss.reset();
            lowSplit.reset();
            highSplit.reset();
            shelf.reset();
            sagEnvelope = 0.0f;

            // Sin rampa al resetear: el sesgo arranca ya en su valor final.
            driveExcess = driveExcessTarget;
            refreshRestOffset();
        }

        float process(float x) noexcept
        {
            // Sesgo dinamico: seguimiento suave del valor pedido por setDrive.
            driveExcess += driveSmoothing * (driveExcessTarget - driveExcess);

            if (std::fabs(driveExcess - offsetExcess) > 1.0e-5f)
                refreshRestOffset();

            // Pre-enfasis: lleva ciertas frecuencias mas cerca de la zona no lineal.
            x = shelf.pre(x);

            float y;

            if (mode == Mode::tube)
            {
                // Sag de la fuente: la envolvente corre el punto de operacion y
                // baja un poco la ganancia cuando el nivel se sostiene. Se resta lo
                // que la curva entrega con entrada 0 EN ESE sesgo, asi el sag no
                // inyecta continua lenta.
                const auto magnitude = std::fmin(std::fabs(x), 1.0f);   // limita el sag
                sagEnvelope += (magnitude > sagEnvelope ? sagAttack : sagRelease) * (magnitude - sagEnvelope);

                const auto shift = kTubeSagBias * sagEnvelope;
                y = (curve(x, shift) - curve(0.0f, shift)) / (1.0f + kTubeSagGain * sagEnvelope);
            }
            else
            {
                // Se resta lo que la curva entrega con entrada 0 (por el sesgo), asi
                // el sesgo genera 2do armonico pero no continua.
                y = curve(x, 0.0f) - restOffset;
            }

            // De-enfasis (inverso del pre-enfasis) justo despues de la curva.
            y = shelf.post(y);

            if (mode == Mode::tape)
                y = hfLoss.process(y);   // perdida de agudos de cinta

            return postEq(y);
        }

    private:
        static float hfLimit(float v, float lo, float hi) noexcept
        {
            return v < lo ? lo : (v > hi ? hi : v);
        }

        /** tanh desplazado en `bias`, con la pendiente en 0 normalizada a 1.
            La asimetria genera 2do armonico; bias = 0 da una curva simetrica. */
        static float asym(float x, float bias, float k) noexcept
        {
            const float b = bias * k;
            const float cb = std::tanh(b);
            const float slope = k * (1.0f - cb * cb);
            return (std::tanh(k * x + b) - cb) / (slope > 1.0e-4f ? slope : 1.0e-4f);
        }

        //----- sesgo que crece con el drive
        /** Exponente de la ganancia: 0 = sesgo fijo (como antes), 1 = sesgo
            proporcional a la ganancia. 0.5 mantiene el caracter sin sacar la
            senal de la zona util. */
        static constexpr float kDriveBiasExponent = 0.5f; // 0.5f

        /** Cuanto sesgo (en unidades de entrada al shaper) se suma por cada
            unidad de "exceso de drive". Mas alto = mas 2do armonico al subir SAL. */
        float driveBiasCoefficient() const noexcept
        {
            switch (mode)
            {
            case Mode::tape:    return 0.015f;
            case Mode::console: return 0.08f;
            case Mode::iron:    return 0.07f;
            case Mode::tube:    return 0.08f; //0.15f;
            case Mode::pentode: return 0.006f;
            }

            return 0.0f;
        }

        void updateDriveSmoothing() noexcept
        {
            // ~20 ms, igual que el resto de los suavizados de nivel del plugin.
            driveSmoothing = 1.0f - std::exp(-1.0f / (0.020f * (float)internalRate));
        }

        void refreshRestOffset() noexcept
        {
            offsetExcess = driveExcess;
            driveBias = driveExcess * driveBiasCoefficient();
            restOffset = driveBias != 0.0f ? curve(0.0f, 0.0f) : 0.0f;
        }

        //----- color fijo de cada equipo (shelves suaves, no depende de Character)
        void updateModeFilters() noexcept
        {
            float lowDb = 0.0f, highDb = 0.0f;
            float lowHz = 150.0f, highHz = 6000.0f;

            switch (mode)
            {
            case Mode::tape:    lowDb = 1.2f; lowHz = 90.0f;       break;  // bump de graves de la cabeza
            case Mode::console: lowDb = 2.0f;                      break;  // graves del TG
            case Mode::tube:                 highDb = -1.5f; highHz = 8000.0f; break;
            case Mode::pentode:              highDb = 1.0f; highHz = 3000.0f; break;
            case Mode::iron:    lowDb = 1.5f; lowHz = 120.0f; highDb = -1.0f; highHz = 9000.0f; break;
            }

            lowGain = dbToGain(lowDb);
            highGain = dbToGain(highDb);
            lowSplit.setCutoff(lowHz, (float)internalRate);
            highSplit.setCutoff(highHz, (float)internalRate);

            // Pre/de-enfasis alrededor de la curva (ver cabecera).
            //   postDb < preDb deja un plus fijo a la salida (solo el pentodo).
            switch (mode)
            {
            case Mode::tape:    shelf.configure(ShelfStage::Kind::high, 3500.0f, 9.0f, 9.0f, internalRate); break;
            case Mode::console: shelf.configure(ShelfStage::Kind::low, 110.0f, 3.5f, 3.5f, internalRate); break;
            case Mode::iron:    shelf.configure(ShelfStage::Kind::low, 100.0f, 10.0f, 10.0f, internalRate); break;
            case Mode::tube:    shelf.configure(ShelfStage::Kind::none, 0.0f, 0.0f, 0.0f, internalRate); break;
            case Mode::pentode: shelf.configure(ShelfStage::Kind::high, 2500.0f, 6.0f, 3.0f, internalRate); break;
            }

            // Tiempos del sag de la valvula (ataque rapido, liberacion lenta).
            sagAttack = 1.0f - std::exp(-1.0f / (0.008f * (float)internalRate));
            sagRelease = 1.0f - std::exp(-1.0f / (0.180f * (float)internalRate));
        }

        float postEq(float x) noexcept
        {
            if (lowGain != 1.0f)
            {
                const auto low = lowSplit.process(x);
                x += (lowGain - 1.0f) * low;
            }

            if (highGain != 1.0f)
            {
                const auto low = highSplit.process(x);
                const auto high = x - low;
                x += (highGain - 1.0f) * high;
            }

            return x;
        }

        //----- curvas propias de cada modo (funciones puras, sin estado)
        float curve(float x, float extraBias) const noexcept
        {
            switch (mode)
            {
            case Mode::tape:    return curveTape(x);
            case Mode::console: return curveConsole(x);
            case Mode::tube:    return curveTube(x, extraBias);
            case Mode::pentode: return curvePentode(x);
            case Mode::iron:    return curveIron(x);
            }

            return x;
        }

        // Laurel: -1 -> 0, 0 -> base (sin cambios), +1 -> maximo
        float laurel(float base, float maximo) const noexcept
        {
            return character < 0.0f ? base * (1.0f + character)
                : base + (maximo - base) * character;
        }

        float curveTape(float x) const noexcept
        {
            // Ampex 350: compresion ultra suave. Mezcla de dos rodillas para que
            // los armonicos caigan rapido (3ro > 5to > 7mo, sin dureza).
            const auto xs = x + driveBias;
            const auto soft = std::tanh(1.05f * xs);
            const auto knee = xs / (1.0f + 0.55f * std::fabs(xs));
            auto y = 0.78f * soft + 0.22f * knee;

            return asym(y, laurel(0.012f, 0.35f), 1.0f);   // micro asimetria de cinta
        }

        float curveConsole(float x) const noexcept
        {
            // TG/EMI: transistor de rodilla media. Poco 2do y 3ro/4to presentes:
            // el color esta en el ataque, no en un sesgo grande.
            const auto bias = laurel(0.11f, 0.50f);
            auto y = asym(x + driveBias, bias, 1.50f);
            return y - 0.02f * y * y * y;    // dureza de transistor
        }

        float curveTube(float x, float extraBias) const noexcept
        {
            // Triodo: sesgo de rejilla marcado, 2do armonico claramente dominante
            // sobre el 3ro (es el rasgo que lo distingue del resto).
            // extraBias = corrimiento del punto de operacion por el sag.
            const auto bias = laurel(0.42f, 0.70f);
            auto y = asym(x + driveBias + extraBias, bias, 1.15f);
            return y - 0.04f * y * y * y;    // curvatura de triodo
        }

        float curvePentode(float x) const noexcept
        {
            // Pentodo: dos etapas de compresion => rodilla dura y armonicos
            // impares de orden alto. Character endurece la rodilla.
            const auto xs = x + driveBias;
            const auto k1 = 1.60f + 0.90f * character;
            const auto k2 = 2.40f + 1.40f * character;
            auto y = std::tanh(k2 * std::tanh(k1 * xs) / k1) / k2;
            y -= 0.10f * y * y * y;
            return y + 0.012f * y * y;       // residuo par de una etapa real
        }

        float curveIron(float x) const noexcept
        {
            // Nucleo de hierro: arctan suave (3ro) y una asimetria que crece con
            // la excitacion, asi el 2do armonico aparece al subir el nivel.
            const auto xs = x + driveBias;
            auto y = std::atan(0.75f * kPi * xs) / (0.75f * kPi);
            const auto amount = 0.02f + 0.10f * (std::fabs(x) < 1.0f ? std::fabs(x) : 1.0f);
            y += laurel(amount, amount + 0.25f) * y * y;
            return y;
        }

        //----- pre/de-enfasis
        /** Shelf de un polo y su inverso exacto. `pre` realza (preDb) y `post` lo
            deshace (postDb); con preDb == postDb el par es plano en pequena senal.
            Los dos usan el mismo lowpass de un polo como divisor de bandas. */
        struct ShelfStage
        {
            enum class Kind { none, low, high };

            void configure(Kind newKind, float cornerHz, float preDb, float postDb, double rate) noexcept
            {
                kind = newKind;
                gPre = dbToGain(preDb);
                gPost = dbToGain(postDb);
                a = 1.0f - std::exp(-2.0f * kPi * cornerHz / (float)rate);
            }

            void reset() noexcept { zPre = 0.0f; zPost = 0.0f; }

            float pre(float x) noexcept
            {
                if (kind == Kind::none)
                    return x;

                zPre += a * (x - zPre);
                return kind == Kind::low ? x + (gPre - 1.0f) * zPre
                    : gPre * x - (gPre - 1.0f) * zPre;
            }

            float post(float in) noexcept
            {
                if (kind == Kind::none)
                    return in;

                const auto g = gPost;
                float out;

                if (kind == Kind::low)
                    out = (in - (g - 1.0f) * (1.0f - a) * zPost) / (1.0f + (g - 1.0f) * a);
                else
                    out = (in + (g - 1.0f) * (1.0f - a) * zPost) / (g - (g - 1.0f) * a);

                zPost += a * (out - zPost);
                return out;
            }

            Kind kind = Kind::none;
            float gPre = 1.0f, gPost = 1.0f, a = 1.0f;
            float zPre = 0.0f, zPost = 0.0f;
        };

        /** Sag de la valvula: cuanto corre el punto de operacion por unidad de
            envolvente, y cuanta ganancia se pierde con el nivel sostenido. */
        static constexpr float kTubeSagBias = 0.25f;
        static constexpr float kTubeSagGain = 0.08f;

        //----- estado
        Mode mode = Mode::tape;
        float character = 0.0f;
        double internalRate = 44100.0;
        float lowGain = 1.0f, highGain = 1.0f;
        OnePoleLowpass hfLoss;
        OnePoleLowpass lowSplit;
        OnePoleLowpass highSplit;
        ShelfStage shelf;

        float sagEnvelope = 0.0f;
        float sagAttack = 1.0e-3f, sagRelease = 1.0e-5f;

        float driveExcessTarget = 0.0f;   // pedido por setDrive
        float driveExcess = 0.0f;         // valor suavizado en uso
        float driveSmoothing = 1.0e-3f;
        float driveBias = 0.0f;           // sesgo sumado a la entrada de la curva
        float offsetExcess = 0.0f;        // exceso con el que se calculo restOffset
        float restOffset = 0.0f;          // salida de la curva con entrada 0
    };

} // namespace chimirriqui