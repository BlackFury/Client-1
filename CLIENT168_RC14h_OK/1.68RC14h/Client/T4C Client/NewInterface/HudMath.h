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
