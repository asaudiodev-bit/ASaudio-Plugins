#pragma once

#include <juce_core/juce_core.h>

#include <array>

namespace summing
{
    struct BiquadBandConfig
    {
        juce::String type { "peaking" };
        float frequencyHz { 1000.0f };
        float gainDb { 0.0f };
        float q { 0.707f };
    };

    struct EQConfig
    {
        std::array<BiquadBandConfig, 6> bands {};
        int numBands { 0 };
        float overallGainDb { 0.0f };
        bool valid { false };
    };

    struct WaveshaperConfig
    {
        static constexpr int maxCoefficients = 8;
        static constexpr int lutSize = 1024;

        std::array<float, maxCoefficients> coefficients {};
        int numCoefficients { 0 };
        int degree { 7 };
        float inputScale { 0.4f };
        std::array<float, lutSize> lut {};
        int loadedLutSize { 0 };
        bool valid { false };
    };

    struct CrosstalkConfig
    {
        static constexpr int maxTaps = 64;

        float lToRDbf { -120.0f };
        float rToLDbf { -120.0f };
        std::array<float, maxTaps> lToRCoefficients {};
        std::array<float, maxTaps> rToLCoefficients {};
        int numTaps { 0 };
        bool available { false };
    };

    struct StereoConfig
    {
        float sideGain { 1.0f };
        float midToSideLeakDb { -120.0f };
        float sideToMidLeakDb { -120.0f };
        float measuredWidthDb { 0.0f };
        float measuredCorrelation { 1.0f };
        bool valid { false };
    };

    struct SummingConfig
    {
        float sumGainDb { 0.0f };
        float glueSlope { 1.0f };
        bool available { false };
    };

    /** Correccion del desajuste de canales del original (magnitud y fase L/R).
        Cada canal lleva una ganancia plana y hasta 3 bandas; el allpass que
        modela la diferencia de fase M->S va SOLO en el canal que corresponda. */
    struct ChannelMatchChannelConfig
    {
        static constexpr int maxBands = 3;

        std::array<BiquadBandConfig, maxBands> bands {};
        int numBands { 0 };
        float gainDb { 0.0f };
    };

    struct ChannelMatchConfig
    {
        ChannelMatchChannelConfig left;
        ChannelMatchChannelConfig right;
        bool valid { false };
    };

    struct ModeConfig
    {
        juce::String mode;
        juce::String label;
        EQConfig eq;
        WaveshaperConfig shaper;
        CrosstalkConfig crosstalk;
        StereoConfig stereo;
        SummingConfig summing;
        ChannelMatchConfig channelMatch;
        bool loaded { false };
    };

    struct AnalysisBundle
    {
        std::array<ModeConfig, 5> modes {};
        SummingConfig summing;
        bool valid { false };
    };

    /**
        Carga los JSON de analysis_results.

        Orden de búsqueda:
        1. Variable de entorno SUMMING_ANALYSIS_DATA.
        2. analysis_data/ o Resources/analysis_data/ junto al ejecutable (o sus padres).
        3. Directorio de trabajo actual.
        4. Recursos embebidos (BinaryData).
    */
    class JSONLoader
    {
    public:
        static juce::var loadJSON (const juce::String& fileName);
        static bool loadModeConfig (const juce::String& busID, ModeConfig& configOut);
        static bool loadBundle (AnalysisBundle& bundleOut);
        static juce::File findAnalysisFile (const juce::String& fileName);

    private:
        static void parseEQ (const juce::var& root, EQConfig& configOut);
        static void parseWaveshaper (const juce::var& root, WaveshaperConfig& configOut);
        static void parseCrosstalk (const juce::var& root, CrosstalkConfig& configOut);
        static void parseStereo (const juce::var& root, StereoConfig& configOut);
        static void parseSumming (const juce::var& root, SummingConfig& configOut);
        static void parseChannelMatch (const juce::var& root, ChannelMatchConfig& configOut);
    };
}
