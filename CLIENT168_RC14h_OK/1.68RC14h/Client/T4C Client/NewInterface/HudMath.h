#ifndef T5C_HUD_MATH_H
#define T5C_HUD_MATH_H

#include <stdint.h>

namespace HudMath {
    inline int ChatWidth(int spriteWidth) {
        if (spriteWidth <= 0) return 1280;
        // Legacy artwork leaves an eight-pixel filler on the left.
        if (spriteWidth == 1016 || spriteWidth == 1272) return spriteWidth + 8;
        return spriteWidth;
    }

    inline int ChatRight(int screenWidth, int chatWidth) {
        return screenWidth < chatWidth ? screenWidth : chatWidth;
    }

    // The historical character-sheet sprite has two supported layouts.
    struct CharacterSheetLayout {
        int width;
        int height;
        int titleX;
        int xpLabelY;
        int xpValueY;
        bool extended;
    };

    inline CharacterSheetLayout CharacterSheet(int spriteWidth, int spriteHeight) {
        const bool extended = spriteWidth >= 700 && spriteHeight >= 408;
        CharacterSheetLayout result = {
            extended ? 700 : 576,
            extended ? 408 : 368,
            extended ? 300 : 237,
            extended ? 321 : 281,
            extended ? 342 : 301,
            extended
        };
        return result;
    }

    inline int XPPercent(unsigned level, int64_t total, int64_t previous, int64_t next) {
        if (level == 1) previous = 0;
        if (next <= previous || total <= previous) return 0;
        if (total >= next) return 100;
        // Unsigned differences are exact for ordered signed inputs, including extremes.
        const uint64_t progress = (uint64_t)total - (uint64_t)previous;
        const uint64_t span = (uint64_t)next - (uint64_t)previous;
        const int percent = (int)((double)progress * 100.0 / (double)span);
        return percent < 100 ? percent : 99;
    }
}
#endif
