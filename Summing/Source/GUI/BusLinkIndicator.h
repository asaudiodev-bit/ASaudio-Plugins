#pragma once

#include <ASaudioUI/ASaudioUI.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <cstdint>

namespace summing
{
    /** BusLinkIndicator: estado del enlace entre instancias.

        Dibuja "BUSES: M A B C D" (o solo "M A B C D" en la variante compacta).
        Cada letra se ilumina en brassA cuando ese bus esta vivo y queda en
        inkDim muy tenue cuando falta, de modo que se lee como una leyenda
        discreta del panel y no como un piloto.

        Se usa en el panel de ajustes, en la fila informativa "Bus link"
        (variante compacta, sin el rotulo "BUSES:").

        No captura raton: es informacion, no un control.
    */
    class BusLinkIndicator : public juce::Component
    {
    public:
        BusLinkIndicator()
        {
            setInterceptsMouseClicks (false, false);
            setOpaque (false);
        }

        /** mask bit 0=A, 1=B, 2=C, 3=D, 4=Mix. */
        void setMask (std::uint32_t mask)
        {
            if (mask == currentMask)
                return;

            currentMask = mask;
            repaint();
        }

        /** true = "BUSES: M A B C D"; false = "M A B C D" (espacios cortos). */
        void setShowCaption (bool shouldShowCaption)
        {
            if (showCaption == shouldShowCaption)
                return;

            showCaption = shouldShowCaption;
            repaint();
        }

        /** Ancho necesario para el texto actual, con la fuente del tema. */
        int getPreferredWidth() const
        {
            const auto font = labelFont();

            return juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (font, fullText()))) + 4;
        }

        int getPreferredHeight() const
        {
            return juce::roundToInt (std::ceil (labelFont().getHeight()));
        }

        void paint (juce::Graphics& graphics) override
        {
            const auto& theme = asaudio::ASaudioLookAndFeel::themeOf (*this);
            const auto bounds = getLocalBounds().toFloat();

            if (bounds.getWidth() <= 1.0f || bounds.getHeight() <= 1.0f)
                return;

            const auto font = labelFont();
            graphics.setFont (font);

            float x = bounds.getCentreX() - juce::GlyphArrangement::getStringWidth (font, fullText()) * 0.5f;

            if (showCaption)
            {
                const juce::String caption ("BUSES: ");
                const auto captionWidth = juce::GlyphArrangement::getStringWidth (font, caption);

                graphics.setColour (theme.inkDim.withAlpha (0.7f));
                graphics.drawText (caption,
                                   juce::Rectangle<float> (x, bounds.getY(), captionWidth, bounds.getHeight()),
                                   juce::Justification::centredLeft, false);

                x += captionWidth;
            }

            for (int i = 0; i < ledCount; ++i)
            {
                const juce::String letter (letters[i]);
                const auto letterWidth = juce::GlyphArrangement::getStringWidth (font, letter);
                const bool on = (currentMask & (1u << visualToBit[i])) != 0;

                graphics.setColour (on ? theme.brassA : theme.inkDim.withAlpha (0.3f));
                graphics.drawText (letter,
                                   juce::Rectangle<float> (x, bounds.getY(), letterWidth, bounds.getHeight()),
                                   juce::Justification::centredLeft, false);

                x += letterWidth;

                if (i < ledCount - 1)
                    x += juce::GlyphArrangement::getStringWidth (font, " ");
            }
        }

    private:
        static constexpr int ledCount = 5;

        juce::String fullText() const
        {
            return showCaption ? juce::String ("BUSES: M A B C D") : juce::String ("M A B C D");
        }

        juce::Font labelFont() const
        {
            // Letras mas grandes para mejor legibilidad en el panel de ajustes.
            return asaudio::Fonts::label (17.0f, true).withExtraKerningFactor (0.06f);
        }

        // Mapeo de indice visual (0..4) a bit del mask:
        //   visual 0 = "M" -> bit 4 (Mix)
        //   visual 1 = "A" -> bit 0 (Bus A)
        //   visual 2 = "B" -> bit 1 (Bus B)
        //   visual 3 = "C" -> bit 2 (Bus C)
        //   visual 4 = "D" -> bit 3 (Bus D)
        static constexpr int visualToBit[5] = { 4, 0, 1, 2, 3 };

        std::uint32_t currentMask = 0;
        bool showCaption = true;

        juce::String letters[ledCount] { "M", "A", "B", "C", "D" };

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BusLinkIndicator)
    };
}
