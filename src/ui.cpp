#include "ui.hpp"

#include <raylib.h>

#include <algorithm>

namespace {

constexpr Color background{28, 30, 32, 255};
constexpr Color panel{34, 36, 39, 255};
constexpr Color plot_background{25, 28, 30, 255};
constexpr Color border{86, 90, 94, 255};
constexpr Color grid{57, 62, 66, 255};
constexpr Color muted{161, 166, 170, 255};
constexpr Color text{233, 235, 236, 255};
constexpr Color green{112, 199, 101, 255};
constexpr Color green_button{59, 119, 62, 255};

float text_width(const Font& font, const char* value, float size)
{
    return MeasureTextEx(font, value, size, 0).x;
}

void draw_text(const Font& font, const char* value, float x, float y, float size, Color color = text)
{
    DrawTextEx(font, value, {x, y}, size, 0, color);
}

void draw_button(const Font& font, Rectangle bounds, const char* label, bool primary = false)
{
    const Color fill = primary ? green_button : panel;
    DrawRectangleRounded(bounds, 0.24f, 8, fill);
    DrawRectangleRoundedLinesEx(bounds, 0.24f, 8, 1, primary ? fill : border);
    draw_text(font, label, bounds.x + (bounds.width - text_width(font, label, 17)) / 2,
              bounds.y + (bounds.height - 17) / 2, 17);
}

void draw_slider(float x, float y, float width, float position, bool bypassed = false)
{
    const float knob_x = x + width * position;
    DrawLineEx({x, y}, {x + width, y}, 6, border);
    DrawLineEx({x, y}, {knob_x, y}, 6, bypassed ? border : green);
    DrawCircleV({knob_x, y}, 7, bypassed ? muted : text);
}

void draw_control(const Font& font, Rectangle card, const char* label, const char* value,
                  float position, bool bypassed = false)
{
    DrawRectangleRounded(card, 0.14f, 8, panel);
    DrawRectangleRoundedLinesEx(card, 0.14f, 8, 1, border);
    constexpr float default_size = 16;
    const float text_span = text_width(font, label, default_size) + text_width(font, value, default_size);
    const float size = default_size * std::min(1.0f, (card.width - 34) / text_span);
    draw_text(font, label, card.x + 12, card.y + 11, size, bypassed ? muted : text);
    draw_text(font, value, card.x + card.width - 12 - text_width(font, value, size),
              card.y + 11, size, muted);
    draw_slider(card.x + 17, card.y + 47, card.width - 34, position, bypassed);
}

void draw_scope(const Font& font, Rectangle bounds)
{
    DrawRectangleRec(bounds, plot_background);
    DrawRectangleLinesEx(bounds, 1, border);
    for (int line = 1; line < 12; ++line) {
        const float x = bounds.x + bounds.width * line / 12;
        DrawLineV({x, bounds.y}, {x, bounds.y + bounds.height}, grid);
    }
    for (int line = 0; line <= 10; ++line) {
        const float y = bounds.y + bounds.height * line / 10;
        DrawLineV({bounds.x - 4, y}, {bounds.x + bounds.width, y}, line == 5 ? border : grid);
        const char* label = TextFormat("%.1f", (5 - line) / 5.0);
        draw_text(font, label, bounds.x - 9 - text_width(font, label, 13), y - 6, 13, muted);
    }
}

} // namespace

void draw_ui_mockup(const Font& font)
{
    const float width = static_cast<float>(GetScreenWidth());
    const float height = static_cast<float>(GetScreenHeight());
    const float controls_top = height - 90;
    const float transport_top = controls_top - 61;

    ClearBackground(background);
    DrawLineV({0, 58}, {width, 58}, border);
    DrawLineV({0, transport_top}, {width, transport_top}, border);
    DrawLineV({0, controls_top}, {width, controls_top}, border);

    draw_text(font, "No file loaded", 20, 18, 22, muted);
    draw_button(font, {width - 137, 12, 118, 34}, "Open WAV");
    draw_scope(font, {49, 79, width - 68, transport_top - 103});

    const float transport_y = transport_top + 15;
    draw_button(font, {18, transport_y, 83, 33}, "Play", true);
    draw_button(font, {110, transport_y, 65, 33}, "Stop");
    draw_text(font, "0:00", 191, transport_y + 8, 17);
    draw_text(font, "0:00", width - 18 - text_width(font, "0:00", 17), transport_y + 8, 17);
    draw_slider(242, transport_y + 17, width - 315, 0, true);

    constexpr float gap = 11;
    constexpr float margin = 14;
    const float card_width = (width - 2 * margin - 3 * gap) / 4;
    const auto card = [&](int index) {
        return Rectangle{margin + (card_width + gap) * index, controls_top + 12, card_width, 65};
    };

    draw_control(font, card(0), "Volume", "100%", 1);
    draw_control(font, card(1), "Speed / Pitch", "1.00\xC3\x97", 0.62f);
    draw_control(font, card(2), "Low-pass", "Off", 1, true);
    draw_control(font, card(3), "High-pass", "Off", 0, true);
}
