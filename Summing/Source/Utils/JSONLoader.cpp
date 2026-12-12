#include "JSONLoader.h"

#include "../Communication/ParameterLink.h"

#include <BinaryData.h>

#include <algorithm>
#include <cmath>

namespace summing
{
    namespace
    {
        juce::var property (const juce::var& value, const char* name)
        {
            if (auto* object = value.getDynamicObject())
                return object->getProperty (juce::Identifier (name));

            return {};
        }

        float asFloat (const juce::var& value, float fallback = 0.0f)
        {
            if (value.isDouble() || value.isInt())
                return static_cast<float> (static_cast<double> (value));

            return fallback;
        }

        juce::String resourceNameFor (const juce::String& fileName)
        {
            juce::String name;

            for (auto character : fileName)
                name << (juce::CharacterFunctions::isLetterOrDigit (character) ? character : '_');

            return name;
        }
    }

    juce::File JSONLoader::findAnalysisFile (const juce::String& fileName)
    {
       #if ! JUCE_DEBUG
        // Release: siempre los datos embebidos (BinaryData). No se busca nada en el disco del usuario,
        // asi el plugin se comporta igual en cualquier PC y no carga archivos ajenos por casualidad.
        juce::ignoreUnused (fileName);
        return {};
       #else
        const auto checkDirectory = [&fileName] (const juce::File& directory) -> juce::File
        {
            const auto candidate = directory.getChildFile (fileName);
            return candidate.existsAsFile() ? candidate : juce::File();
        };

        const auto environmentPath = juce::SystemStats::getEnvironmentVariable ("SUMMING_ANALYSIS_DATA", {});

        if (environmentPath.isNotEmpty())
            if (const auto file = checkDirectory (juce::File (environmentPath)); file.existsAsFile())
                return file;

        auto workingDirectory = juce::File::getCurrentWorkingDirectory();

        for (int depth = 0; depth < 4; ++depth)
        {
            for (const auto& relative : { "analysis_data", "Resources/analysis_data" })
                if (const auto file = checkDirectory (workingDirectory.getChildFile (relative)); file.existsAsFile())
                    return file;

            workingDirectory = workingDirectory.getParentDirectory();
        }

        auto executableDirectory = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                                       .getParentDirectory();

        for (int depth = 0; depth < 8; ++depth)
        {
            for (const auto& relative : { "analysis_data", "Resources/analysis_data" })
                if (const auto file = checkDirectory (executableDirectory.getChildFile (relative)); file.existsAsFile())
                    return file;

            executableDirectory = executableDirectory.getParentDirectory();
        }

        return {};
       #endif
    }

    juce::var JSONLoader::loadJSON (const juce::String& fileName)
    {
        if (const auto file = findAnalysisFile (fileName); file.existsAsFile())
            return juce::JSON::parse (file.loadFileAsString());

        int resourceSize = 0;
        const auto resourceName = resourceNameFor (fileName);

        if (const auto* resourceData = BinaryData::getNamedResource (resourceName.toRawUTF8(), resourceSize))
            if (resourceData != nullptr && resourceSize > 0)
                return juce::JSON::parse (juce::String::fromUTF8 (resourceData, resourceSize));

        return {};
    }

    void JSONLoader::parseEQ (const juce::var& root, EQConfig& configOut)
    {
        const auto biquads = property (root, "biquads");
        const auto bands = property (biquads, "bands");

        if (auto* array = bands.getArray())
        {
            const auto count = juce::jmin (static_cast<int> (array->size()), static_cast<int> (configOut.bands.size()));

            for (int i = 0; i < count; ++i)
            {
                const auto& band = (*array)[i];
                auto& target = configOut.bands[static_cast<size_t> (i)];

                const auto type = property (band, "type").toString();
                target.type = type.isNotEmpty() ? type : "peaking";
                target.frequencyHz = asFloat (property (band, "frequency_hz"), 1000.0f);
                target.gainDb = asFloat (property (band, "gain_db"), 0.0f);
                target.q = juce::jmax (0.05f, asFloat (property (band, "q"), 0.707f));
            }

            configOut.numBands = count;
        }

        configOut.overallGainDb = asFloat (property (biquads, "overall_gain_db"), 0.0f);
        configOut.valid = configOut.numBands > 0;
    }

    void JSONLoader::parseWaveshaper (const juce::var& root, WaveshaperConfig& configOut)
    {
        const auto chebyshev = property (root, "chebyshev");
        const auto coefficients = property (chebyshev, "coefficients");

        if (auto* array = coefficients.getArray())
        {
            const auto count = juce::jmin (static_cast<int> (array->size()),
                                           static_cast<int> (configOut.coefficients.size()));

            for (int i = 0; i < count; ++i)
                configOut.coefficients[static_cast<size_t> (i)] = asFloat ((*array)[i]);

            configOut.numCoefficients = count;
        }

        configOut.degree = juce::jlimit (1, 15, static_cast<int> (asFloat (property (chebyshev, "degree"), 7.0f)));
        configOut.inputScale = juce::jmax (0.0001f, asFloat (property (chebyshev, "input_scale"), 0.4f));

        const auto lut = property (root, "lut");
        const auto lutValues = property (lut, "y");

        if (auto* array = lutValues.getArray())
        {
            const auto count = juce::jmin (static_cast<int> (array->size()),
                                           static_cast<int> (configOut.lut.size()));

            for (int i = 0; i < count; ++i)
                configOut.lut[static_cast<size_t> (i)] = asFloat ((*array)[i]);

            configOut.loadedLutSize = count;
        }

        configOut.valid = configOut.numCoefficients > 0;
    }

    void JSONLoader::parseCrosstalk (const juce::var& root, CrosstalkConfig& configOut)
    {
        const auto measurements = property (root, "measurements");
        const auto leftToRight = property (measurements, "L_to_R");
        const auto rightToLeft = property (measurements, "R_to_L");

        configOut.lToRDbf = asFloat (property (leftToRight, "broadband_db"), -120.0f);
        configOut.rToLDbf = asFloat (property (rightToLeft, "broadband_db"), -120.0f);
        configOut.available = property (root, "available").operator bool();

        // TODO: derivar un FIR de 64 taps desde spectral_filter_db.
        // De momento se usa un FIR de 1 tap calibrado con el sangrado broadband,
        // que es suficiente para el esqueleto y no asigna memoria en el audio thread.
        if (configOut.available)
        {
            configOut.numTaps = 1;
            configOut.lToRCoefficients[0] = std::pow (10.0f, configOut.lToRDbf / 20.0f);
            configOut.rToLCoefficients[0] = std::pow (10.0f, configOut.rToLDbf / 20.0f);
        }
        else
        {
            configOut.numTaps = 0;
            configOut.lToRCoefficients.fill (0.0f);
            configOut.rToLCoefficients.fill (0.0f);
        }
    }

    void JSONLoader::parseStereo (const juce::var& root, StereoConfig& configOut)
    {
        const auto statistics = property (root, "statistics");
        const auto calibrated = property (root, "calibrated_ms");

        configOut.measuredWidthDb = asFloat (property (statistics, "width_db"), 0.0f);
        configOut.measuredCorrelation = asFloat (property (statistics, "correlation"), 1.0f);
        configOut.sideGain = 1.0f;
        configOut.midToSideLeakDb = asFloat (property (calibrated, "mid_to_side_leak_db"), -120.0f);
        configOut.sideToMidLeakDb = asFloat (property (calibrated, "side_to_mid_leak_db"), -120.0f);
        configOut.valid = statistics.isObject();
    }

    void JSONLoader::parseSumming (const juce::var& root, SummingConfig& configOut)
    {
        const auto glue = property (root, "glue");
        const auto levelDependentGain = property (glue, "level_dependent_gain");

        configOut.sumGainDb = asFloat (property (glue, "sum_over_linear_sum_db"), 0.0f);
        configOut.glueSlope = asFloat (property (levelDependentGain, "slope_db_per_db"), 1.0f);
        configOut.available = glue.isObject();
    }

    void JSONLoader::parseChannelMatch (const juce::var& root, ChannelMatchConfig& configOut)
    {
        const auto match = property (root, "channel_match");

        if (! match.isObject())
            return;

        const auto readChannel = [] (const juce::var& channelVar,
                                     ChannelMatchChannelConfig& target)
        {
            target = {};
            target.gainDb = asFloat (property (channelVar, "gain_db"), 0.0f);

            const auto bands = property (channelVar, "bands");

            if (auto* array = bands.getArray())
            {
                const auto count = juce::jmin (static_cast<int> (array->size()),
                                               static_cast<int> (target.bands.size()));

                for (int i = 0; i < count; ++i)
                {
                    const auto& band = (*array)[i];
                    auto& out = target.bands[static_cast<size_t> (i)];

                    const auto type = property (band, "type").toString();
                    out.type = type.isNotEmpty() ? type : "peaking";
                    out.frequencyHz = asFloat (property (band, "frequency_hz"), 1000.0f);
                    out.gainDb = asFloat (property (band, "gain_db"), 0.0f);
                    out.q = juce::jmax (0.05f, asFloat (property (band, "q"), 0.707f));
                }

                target.numBands = count;
            }
        };

        readChannel (property (match, "left"), configOut.left);
        readChannel (property (match, "right"), configOut.right);

        // Incluso sin bandas la ganancia por canal puede estar compensando un
        // desbalance, asi que se considera valido si existe el objeto.
        configOut.valid = configOut.left.numBands > 0 || configOut.right.numBands > 0;
    }

    bool JSONLoader::loadModeConfig (const juce::String& busID, ModeConfig& configOut)
    {
        configOut = {};
        configOut.mode = busID;

        const auto frequencyResponse = loadJSON ("freq_response_" + busID + ".json");

        if (! frequencyResponse.isVoid())
        {
            parseEQ (frequencyResponse, configOut.eq);
            configOut.label = property (frequencyResponse, "label").toString();
        }

        const auto waveshaper = loadJSON ("waveshaper_" + busID + ".json");
        if (! waveshaper.isVoid())
            parseWaveshaper (waveshaper, configOut.shaper);

        const auto crosstalk = loadJSON ("crosstalk_" + busID + ".json");
        if (! crosstalk.isVoid())
            parseCrosstalk (crosstalk, configOut.crosstalk);

        const auto stereo = loadJSON ("stereo_" + busID + ".json");
        if (! stereo.isVoid())
            parseStereo (stereo, configOut.stereo);

        configOut.loaded = configOut.eq.valid || configOut.shaper.valid;
        return configOut.loaded;
    }

    bool JSONLoader::loadBundle (AnalysisBundle& bundleOut)
    {
        bundleOut = {};

        for (int i = 0; i < numBuses; ++i)
        {
            const auto bus = static_cast<BusId> (i);
            loadModeConfig (busIdToString (bus), bundleOut.modes[static_cast<size_t> (i)]);
        }

        const auto summing = loadJSON ("summing_behavior.json");

        if (! summing.isVoid())
        {
            parseSumming (summing, bundleOut.summing);
            bundleOut.modes[static_cast<size_t> (BusId::mixBus)].summing = bundleOut.summing;
        }

        bundleOut.valid = std::any_of (bundleOut.modes.begin(), bundleOut.modes.end(),
                                       [] (const ModeConfig& mode) { return mode.loaded; });

        return bundleOut.valid;
    }
}
