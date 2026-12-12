#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <cmath>

namespace summing
{
    enum class BusId : int
    {
        busA = 0,
        busB = 1,
        busC = 2,
        busD = 3,
        mixBus = 4,
        count = 5
    };

    constexpr int numBuses = static_cast<int> (BusId::count);

    enum class GlobalParamId : int
    {
        drive = 0,
        eqGain = 1,
        hfBoost = 2,
        mfBoost = 3,
        crosstalk = 4,
        width = 5,
        mixbusGlue = 6,
        inputTrim = 7,
        outputGain = 8,
        globalPower = 9,

        // Ajustes de UI compartidos (NO son parametros del APVTS: no tienen ID
        // local ni entrada en globalIds). Se propagan solo por notificacion.
        oversampling = 10,
        meterMode = 11,
        theme = 12,

        // Piso de ruido ON/OFF (checkbox "Noise floor" de Settings). Mismo
        // tratamiento que los tres anteriores: 1.0 = encendido, 0.0 = apagado.
        noiseFloor = 13,

        count = 14
    };

    constexpr int numGlobalParams = static_cast<int> (GlobalParamId::count);

    inline const char* busIdToString(BusId bus) noexcept
    {
        switch (bus)
        {
        case BusId::busA:   return "BusA";
        case BusId::busB:   return "BusB";
        case BusId::busC:   return "BusC";
        case BusId::busD:   return "BusD";
        case BusId::mixBus: return "MixBus";
        case BusId::count:  break;
        }

        return "BusA";
    }

    inline juce::String busDisplayName(BusId bus)
    {
        switch (bus)
        {
        case BusId::busA:   return "BUS A";
        case BusId::busB:   return "BUS B";
        case BusId::busC:   return "BUS C";
        case BusId::busD:   return "BUS D";
        case BusId::mixBus: return "MIX BUS";
        case BusId::count:  break;
        }

        return "BUS A";
    }

    inline BusId busIdFromString(const juce::String& text, BusId fallback = BusId::busA) noexcept
    {
        for (int i = 0; i < numBuses; ++i)
        {
            const auto candidate = static_cast<BusId>(i);

            if (text.equalsIgnoreCase(busIdToString(candidate)))
                return candidate;
        }

        return fallback;
    }

    inline BusId busIdFromIndex(int index, BusId fallback = BusId::busA) noexcept
    {
        if (index >= 0 && index < numBuses)
            return static_cast<BusId>(index);

        return fallback;
    }

    /**
        Relacion entre los parametros compartidos entre instancias y los
        parametros locales de cada instancia.

        OJO: estar en globalIds NO implica sincronizarse; ver isShared().
        INPUT / DRIVE / OUTPUT siguen en la lista por compatibilidad de IDs y
        presets, pero son locales desde 2026-11-17.

        Los IDs son estables: cambiarlos rompe presets y automatizacion.
    */
    struct ParameterLink
    {
        /** Numero de parametros que existen como parametro del APVTS.
            GlobalParamId puede tener mas entradas (oversampling, meterMode):
            esos ajustes de UI no se registran como listeners del APVTS. */
        inline static constexpr int numApvtsParams = 10;

        inline static constexpr std::array<const char*, numApvtsParams> globalIds
        {
            "drive",
            "eq_gain",
            "hf_boost",
            "mf_boost",
            "crosstalk",
            "width",
            "mixbus_glue",
            "input_trim",
            "output_gain",
            "global_power"
        };

        /** Devuelve true si el ID local corresponde a un parametro global. */
        static bool isGlobal(const juce::String& parameterID) noexcept
        {
            const auto id = toGlobal(parameterID);
            return id != GlobalParamId::count;
        }

        /**
            Devuelve true si el parametro se SINCRONIZA entre instancias.

            INPUT / DRIVE / OUTPUT quedan locales a cada instancia: mover los
            knobs del Mix Bus NO debe cambiar el nivel de los buses A-D.
            (Los buses A-D usan los valores medidos por defecto; sus knobs
            estan ocultos y mas adelante tendran sus propios faders.)
        */
        static bool isShared(GlobalParamId parameter) noexcept
        {
            switch (parameter)
            {
            case GlobalParamId::drive:
            case GlobalParamId::inputTrim:
            case GlobalParamId::outputGain:
                return false;

                // El factor de oversampling, el modo de medidor, el tema y el piso
                // de ruido se linkean entre instancias: cambiarlos en una los
                // cambia en todas.
            case GlobalParamId::oversampling:
            case GlobalParamId::meterMode:
            case GlobalParamId::theme:
            case GlobalParamId::noiseFloor:
                return true;

            case GlobalParamId::globalPower:
            default:
                return true;
            }
        }

        /** Devuelve GlobalParamId::count si el ID no es global. */
        static GlobalParamId toGlobal(const juce::String& parameterID) noexcept
        {
            for (int i = 0; i < numApvtsParams; ++i)
                if (parameterID == globalIds[static_cast<size_t>(i)])
                    return static_cast<GlobalParamId>(i);

            return GlobalParamId::count;
        }

        /** Hoy todos los buses comparten el mismo ID local, pero el mapeo queda centralizado.
            Devuelve "" si el parametro no existe en el APVTS (oversampling, meterMode). */
        static const char* localIdFor(GlobalParamId parameter) noexcept
        {
            const auto index = static_cast<int> (parameter);

            if (index >= 0 && index < numApvtsParams)
                return globalIds[static_cast<size_t>(index)];

            return "";
        }

        static const char* displayName(GlobalParamId parameter) noexcept
        {
            switch (parameter)
            {
            case GlobalParamId::drive:        return "Drive";
            case GlobalParamId::eqGain:       return "EQ Gain";
            case GlobalParamId::hfBoost:      return "HF Boost";
            case GlobalParamId::mfBoost:      return "MF Boost";
            case GlobalParamId::crosstalk:    return "Crosstalk";
            case GlobalParamId::width:        return "Width";
            case GlobalParamId::mixbusGlue:   return "Glue";
            case GlobalParamId::inputTrim:    return "Input Trim";
            case GlobalParamId::outputGain:   return "Output Gain";
            case GlobalParamId::globalPower:  return "Global Power";
            case GlobalParamId::oversampling: return "Oversampling";
            case GlobalParamId::meterMode:    return "Meter Mode";
            case GlobalParamId::theme:        return "Theme";
            case GlobalParamId::noiseFloor:   return "Noise Floor";
            case GlobalParamId::count:        break;
            }

            return "";
        }
    };

    /**
        Texto de una ganancia en dB con 1 decimal, o 2 si el valor tiene
        centesimas: nunca mas de 2. Sin unidad, cada control decide si la anade.

        Existe porque los parametros del APVTS se declaran con interval = 0 y en
        ese caso JUCE formatea sus valores con SIETE decimales ("-3.0000000"),
        que es lo que se veia en los knobs y en la automatizacion del host.
    */
    inline juce::String dbText(double value)
    {
        auto rounded = std::round(value * 100.0) / 100.0;

        if (std::abs(rounded) < 1.0e-9)
            rounded = 0.0;

        const auto singleDecimal = std::round(rounded * 10.0) / 10.0;
        const auto decimals = std::abs(rounded - singleDecimal) < 1.0e-9 ? 1 : 2;

        return (rounded > 0.0 ? "+" : "") + juce::String(rounded, decimals);
    }
}