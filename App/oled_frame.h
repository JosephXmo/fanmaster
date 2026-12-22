#pragma once

#include "classic_font.h"
#include <cstdio>
#include <cstring>

class OledFrame {
public:
    static constexpr unsigned width = 128;
    static constexpr unsigned height = 64;
    uint8_t pages[height / 8][width]{};

    void status(const char *version, float rpm, unsigned duty, bool rpmMode, unsigned target,
                bool thermal, const char *stationIp, bool hasClimate, float temperature, float humidity)
    {
        clear();
        char line[48];
        std::snprintf(line, sizeof(line), "FANMASTER  VER %s", version);
        text(0, 1, line);
        for (auto &column : pages[1]) column |= 1u << 2; // Full-width rule at y=10.

        std::snprintf(line, sizeof(line), "RPM %u", unsigned(double(rpm) + 0.5));
        text(14, 2, line);
        if (rpmMode && !thermal)
            std::snprintf(line, sizeof(line), "DUTY %u%% SET %u", duty, target);
        else
            std::snprintf(line, sizeof(line), "DUTY %u%% %s", duty, thermal ? "THERMAL" : "MANUAL");
        text(34, 1, line);
        std::snprintf(line, sizeof(line), "IP   %s", stationIp ? stationIp : "not connected");
        text(44, 1, line);

        if (hasClimate) {
            // Match Arduino Print's one-decimal rounding, including values close to zero.
            const double rounded = (temperature < 0 ? -double(temperature) : double(temperature)) + 0.05;
            const unsigned whole = unsigned(rounded);
            const unsigned tenth = unsigned((rounded - whole) * 10);
            std::snprintf(line, sizeof(line), "TEMP %s%u.%uC  HUMI %u%%", temperature < 0 ? "-" : "",
                          whole, tenth, unsigned(double(humidity) + 0.5));
            text(54, 1, line);
        } else {
            text(54, 1, "TEMP --.-C H --%");
        }
    }

    void powerPrompt(bool boot)
    {
        clear();
        text(14, 1, boot ? "Press any key to" : "Hold ^ and * for");
        text(26, 1, boot ? "power on." : "1 second to power on");
        if (!boot) text(38, 1, "the fan.");
    }

private:
    void clear() { std::memset(pages, 0, sizeof(pages)); }

    void text(unsigned y, unsigned scale, const char *s)
    {
        for (unsigned x = 0; *s && x < width; ++s, x += 6 * scale) {
            const unsigned char character = *s;
            if (character < 32 || character > 126) continue;
            const auto &glyph = classicFont[character - 32];
            for (unsigned col = 0; col < 5; ++col) {
                for (unsigned bit = 0; bit < 8; ++bit) {
                    if (!(glyph[col] & (1u << bit))) continue;
                    for (unsigned dy = 0; dy < scale; ++dy) {
                        const unsigned py = y + bit * scale + dy;
                        for (unsigned dx = 0; dx < scale; ++dx) {
                            const unsigned px = x + col * scale + dx;
                            if (px < width && py < height)
                                pages[py / 8][px] |= 1u << (py % 8);
                        }
                    }
                }
            }
        }
    }
};
