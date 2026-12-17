#include "Renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
constexpr SDL_Color DEFAULT_FOREGROUND{255, 255, 255, 255};
constexpr SDL_Color DEFAULT_BACKGROUND{0, 0, 0, 255};

void AppendUTF8(std::uint32_t codepoint, char*& output)
{
    if (codepoint <= 0x7F)
        *output++ = static_cast<char>(codepoint);
    else if (codepoint <= 0x7FF)
    {
        *output++ = static_cast<char>(0xC0 | (codepoint >> 6));
        *output++ = static_cast<char>(0x80 | (codepoint & 0x3F));
    }
    else if (codepoint <= 0xFFFF)
    {
        *output++ = static_cast<char>(0xE0 | (codepoint >> 12));
        *output++ = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
        *output++ = static_cast<char>(0x80 | (codepoint & 0x3F));
    }
    else
    {
        *output++ = static_cast<char>(0xF0 | (codepoint >> 18));
        *output++ = static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
        *output++ = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
        *output++ = static_cast<char>(0x80 | (codepoint & 0x3F));
    }
}

bool HasVisibleGlyph(const VTermScreenCell& cell)
{
    if (cell.chars[0] == 0 || cell.chars[0] == static_cast<std::uint32_t>(-1) ||
        cell.attrs.conceal)
        return false;

    if (cell.chars[0] == ' ' && cell.chars[1] == 0)
        return false;

    return true;
}

bool HasVisibleDecoration(const VTermScreenCell& cell)
{
    if (cell.chars[0] == static_cast<std::uint32_t>(-1) || cell.attrs.conceal)
        return false;

    return cell.attrs.underline != VTERM_UNDERLINE_OFF || cell.attrs.strike != 0;
}

Uint8 ComputeFadeInAlpha(Uint32 elapsedMs, bool& stillFading)
{
    if (elapsedMs >= Renderer::FADE_IN_MS)
    {
        stillFading = false;
        return 255;
    }

    stillFading = true;
    const float t = static_cast<float>(elapsedMs) / static_cast<float>(Renderer::FADE_IN_MS);
    return static_cast<Uint8>(std::lround(std::clamp(t, 0.0f, 1.0f) * 255.0f));
}

Uint8 ComputeFadeOutAlpha(Uint32 elapsedMs, Uint32 durationMs, Uint8 startAlpha)
{
    if (elapsedMs >= durationMs)
        return 0;

    const float remaining = 1.0f -
        (static_cast<float>(elapsedMs) / static_cast<float>(durationMs));
    return static_cast<Uint8>(
        std::lround(static_cast<float>(startAlpha) * std::clamp(remaining, 0.0f, 1.0f)));
}
} // namespace

Renderer::~Renderer()
{
    Shutdown();
}

bool Renderer::Initialize(SDL_Renderer* sdlRenderer, TTF_Font* sdlFont,
                          int cellPadding, int glyphWidth, int glyphHeight)
{
    if (!sdlRenderer || !sdlFont || glyphWidth < 1 || glyphHeight < 1)
        return false;

    Shutdown();
    renderer = sdlRenderer;
    font = sdlFont;
    padding = cellPadding;
    cellWidth = glyphWidth;
    cellHeight = glyphHeight;
    return true;
}

void Renderer::Shutdown()
{
    for (auto& [key, glyph] : glyphs)
    {
        (void)key;
        if (glyph.texture)
            SDL_DestroyTexture(glyph.texture);
    }
    glyphs.clear();
    cellStates.clear();
    prevRows = 0;
    prevColumns = 0;
    animating = false;
    cursor = CursorAnim{};
    renderer = nullptr;
    font = nullptr;
}

bool Renderer::IsAnimating() const
{
    return animating;
}

void Renderer::StartFadeOut(CellState& state, Uint32 now) const
{
    if (!state.hasText)
        return;

    bool stillFading = false;
    const Uint8 oldAlpha = state.fadingIn
        ? ComputeFadeInAlpha(now - state.fadeInStartTicks, stillFading)
        : 255;

    if (oldAlpha > 0)
    {
        FadingCell ghost{};
        ghost.key = state.key;
        ghost.foreground = state.foreground;
        ghost.width = state.width;
        ghost.underline = state.underline;
        ghost.strike = state.strike;
        ghost.startTicks = now;
        ghost.startAlpha = oldAlpha;
        ghost.durationMs = std::max<Uint32>(1, static_cast<Uint32>(
            std::lround(static_cast<float>(FADE_OUT_MS) *
                        (static_cast<float>(oldAlpha) / 255.0f))));
        if (state.fadingOut.size() >= 2)
        {
            auto faintest = std::min_element(
                state.fadingOut.begin(), state.fadingOut.end(),
                [now](const FadingCell& a, const FadingCell& b) {
                    return ComputeFadeOutAlpha(now - a.startTicks, a.durationMs, a.startAlpha) <
                           ComputeFadeOutAlpha(now - b.startTicks, b.durationMs, b.startAlpha);
                });
            state.fadingOut.erase(faintest);
        }
        state.fadingOut.push_back(ghost);
    }

    state.hasText = false;
    state.fadingIn = false;
}

void Renderer::DrawCellText(int row, int column, const GlyphKey& key,
                            SDL_Color foreground, Uint8 alpha, int span,
                            int underline, bool strike)
{
    if (alpha == 0)
        return;

    const int x = padding + column * cellWidth;
    const int y = padding + row * cellHeight;
    const Uint8 finalAlpha = static_cast<Uint8>(
        (static_cast<int>(foreground.a) * static_cast<int>(alpha)) / 255);
    if (finalAlpha == 0)
        return;

    if (key.chars[0] != 0)
    {
        if (Glyph* glyph = GetGlyph(key))
        {
            SDL_SetTextureColorMod(glyph->texture, foreground.r,
                                   foreground.g, foreground.b);
            SDL_SetTextureAlphaMod(glyph->texture, finalAlpha);
            SDL_Rect destination{x, y, glyph->width, glyph->height};
            SDL_RenderCopy(renderer, glyph->texture, nullptr, &destination);
        }
    }

    if (underline != VTERM_UNDERLINE_OFF || strike)
    {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, foreground.r, foreground.g,
                               foreground.b, finalAlpha);

        if (underline != VTERM_UNDERLINE_OFF)
        {
            const int underlineY = y + cellHeight - 2;
            SDL_RenderDrawLine(renderer, x, underlineY,
                               x + cellWidth * span - 1, underlineY);
            if (underline == VTERM_UNDERLINE_DOUBLE)
                SDL_RenderDrawLine(renderer, x, underlineY - 2,
                                   x + cellWidth * span - 1, underlineY - 2);
            if (underline == VTERM_UNDERLINE_CURLY)
            {
                for (int dx = 0; dx < cellWidth * span; dx += 4)
                    SDL_RenderDrawLine(renderer, x + dx, underlineY - (dx / 2 % 2),
                                       std::min(x + dx + 2, x + cellWidth * span - 1),
                                       underlineY - ((dx + 2) / 2 % 2));
            }
        }

        if (strike)
        {
            SDL_RenderDrawLine(renderer, x, y + cellHeight / 2,
                               x + cellWidth * span - 1, y + cellHeight / 2);
        }
    }
}

void Renderer::Render(Terminal& terminal)
{
    if (!renderer || !font)
        return;

    const int rows = terminal.GetRows();
    const int columns = terminal.GetColumns();
    const Uint32 now = SDL_GetTicks();

    bool snappedOnResize = false;
    if (rows != prevRows || columns != prevColumns)
    {
        snappedOnResize = prevRows > 0 && prevColumns > 0;
        cellStates.assign(static_cast<std::size_t>(std::max(0, rows * columns)), CellState{});
        prevRows = rows;
        prevColumns = columns;
    }

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);

    // Pass 1: draw cell backgrounds and update cell fade states.
    for (int row = 0; row < rows; ++row)
    {
        for (int column = 0; column < columns; ++column)
        {
            const std::size_t index = static_cast<std::size_t>(row * columns + column);
            CellState& state = cellStates[index];

            VTermScreenCell cell{};
            // chars[0] == (uint32_t)-1 marks the right half of a double-width char.
            if (!terminal.GetViewCell(row, column, cell) ||
                cell.chars[0] == static_cast<std::uint32_t>(-1))
            {
                StartFadeOut(state, now);
                continue;
            }

            const int x = padding + column * cellWidth;
            const int y = padding + row * cellHeight;
            const int span = cell.width > 1 ? cell.width : 1;
            SDL_Rect cellRect{x, y, cellWidth * span, cellHeight};

            // Selected text is drawn inverted (flips again if already reversed).
            const bool inverted = (cell.attrs.reverse != 0) != terminal.IsSelected(row, column);
            const VTermColor& foregroundColor = inverted ? cell.bg : cell.fg;
            const VTermColor& backgroundColor = inverted ? cell.fg : cell.bg;

            SDL_Color background = ResolveColor(terminal, backgroundColor, false);
            SDL_SetRenderDrawColor(renderer, background.r, background.g,
                                   background.b, background.a);
            SDL_RenderFillRect(renderer, &cellRect);

            const bool visibleGlyph = HasVisibleGlyph(cell);
            const bool visibleDecor = HasVisibleDecoration(cell);
            const bool hasText = visibleGlyph || visibleDecor;
            const SDL_Color foreground = ResolveColor(terminal, foregroundColor, true);

            GlyphKey currentKey{};
            if (visibleGlyph)
                std::memcpy(currentKey.chars.data(), cell.chars, sizeof(cell.chars));
            if (hasText)
            {
                currentKey.bold = cell.attrs.bold != 0;
                currentKey.italic = cell.attrs.italic != 0;
            }

            const bool sameText = (state.hasText == hasText) &&
                                  (!hasText || state.key == currentKey);

            if (sameText)
            {
                if (hasText)
                {
                    state.foreground = foreground;
                    state.width = span;
                    state.underline = cell.attrs.underline;
                    state.strike = cell.attrs.strike != 0;
                }
                continue;
            }

            if (!snappedOnResize)
                StartFadeOut(state, now);

            state.hasText = hasText;
            state.key = currentKey;
            state.foreground = foreground;
            state.width = span;
            state.underline = cell.attrs.underline;
            state.strike = cell.attrs.strike != 0;
            state.fadeInStartTicks = now;
            state.fadingIn = !snappedOnResize && hasText;
        }
    }

    // Pass 2: draw fading-out text and current (possibly fading-in) text.
    bool anyAnimating = false;
    for (int row = 0; row < rows; ++row)
    {
        for (int column = 0; column < columns; ++column)
        {
            const std::size_t index = static_cast<std::size_t>(row * columns + column);
            CellState& state = cellStates[index];

            for (auto it = state.fadingOut.begin(); it != state.fadingOut.end();)
            {
                const Uint8 alpha = ComputeFadeOutAlpha(
                    now - it->startTicks, it->durationMs, it->startAlpha);
                if (alpha == 0)
                {
                    it = state.fadingOut.erase(it);
                    continue;
                }

                DrawCellText(row, column, it->key, it->foreground, alpha,
                             it->width, it->underline, it->strike);
                anyAnimating = true;
                ++it;
            }

            if (state.hasText)
            {
                Uint8 alpha = 255;
                if (state.fadingIn)
                {
                    bool stillFading = false;
                    alpha = ComputeFadeInAlpha(now - state.fadeInStartTicks, stillFading);
                    state.fadingIn = stillFading;
                    if (stillFading)
                        anyAnimating = true;
                }

                DrawCellText(row, column, state.key, state.foreground, alpha,
                             state.width, state.underline, state.strike);
            }
        }
    }

    RenderCursor(terminal, rows, columns, now);
    animating = anyAnimating || cursor.animating;

    SDL_RenderPresent(renderer);
    terminal.ClearDamage();
}

void Renderer::RenderCursor(const Terminal& terminal, int rows, int columns, Uint32 now)
{
    int cursorRow = 0;
    int cursorColumn = 0;
    terminal.GetCursor(cursorRow, cursorColumn);
    cursorRow += terminal.GetViewOffset();

    const bool inBounds = cursorRow >= 0 && cursorRow < rows &&
                          cursorColumn >= 0 && cursorColumn < columns;
    const bool blinkVisible = !terminal.IsCursorBlinking() ||
                              ((now / 500) % 2 == 0);
    const bool shouldBeVisible = terminal.IsCursorVisible() && blinkVisible && inBounds;

    if (!inBounds)
    {
        cursor.initialized = true;
        cursor.targetVisible = false;
        cursor.startAlpha = 0.0f;
        cursor.currentAlpha = 0.0f;
        cursor.animating = false;
        return;
    }

    if (!cursor.initialized)
    {
        cursor.initialized = true;
        cursor.targetVisible = false;
        cursor.startAlpha = 0.0f;
        cursor.currentAlpha = 0.0f;
        cursor.animating = false;
    }

    if (cursor.animating)
    {
        const Uint32 elapsed = now - cursor.startTicks;
        if (elapsed >= cursor.durationMs)
        {
            cursor.currentAlpha = cursor.targetVisible ? 1.0f : 0.0f;
            cursor.animating = false;
        }
        else
        {
            const float t = std::clamp(
                static_cast<float>(elapsed) / static_cast<float>(cursor.durationMs),
                0.0f, 1.0f);
            const float target = cursor.targetVisible ? 1.0f : 0.0f;
            cursor.currentAlpha = cursor.startAlpha + (target - cursor.startAlpha) * t;
        }
    }

    if (shouldBeVisible != cursor.targetVisible)
    {
        cursor.targetVisible = shouldBeVisible;
        cursor.startAlpha = cursor.currentAlpha;
        cursor.startTicks = now;

        const float target = shouldBeVisible ? 1.0f : 0.0f;
        const float distance = std::abs(target - cursor.startAlpha);
        const Uint32 baseDuration = shouldBeVisible ? FADE_IN_MS : FADE_OUT_MS;
        const Uint32 scaledDuration = static_cast<Uint32>(
            std::lround(static_cast<float>(baseDuration) * distance));

        if (scaledDuration == 0)
        {
            cursor.currentAlpha = target;
            cursor.animating = false;
        }
        else
        {
            cursor.durationMs = scaledDuration;
            cursor.animating = true;
        }
    }

    const int shape = terminal.GetCursorShape();
    const float maxAlpha = shape == VTERM_PROP_CURSORSHAPE_BLOCK ? 128.0f : 255.0f;
    const Uint8 drawAlpha = static_cast<Uint8>(
        std::lround(maxAlpha * std::clamp(cursor.currentAlpha, 0.0f, 1.0f)));
    if (drawAlpha == 0)
        return;

    const int cursorX = padding + cursorColumn * cellWidth;
    const int cursorY = padding + cursorRow * cellHeight;
    SDL_Rect cursorRect{cursorX, cursorY, cellWidth, cellHeight};
    if (shape == VTERM_PROP_CURSORSHAPE_UNDERLINE)
    {
        cursorRect.y += cellHeight - 2;
        cursorRect.h = 2;
    }
    else if (shape == VTERM_PROP_CURSORSHAPE_BAR_LEFT)
    {
        cursorRect.w = 2;
    }

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, drawAlpha);
    SDL_RenderFillRect(renderer, &cursorRect);
}

SDL_Color Renderer::ResolveColor(const Terminal& terminal, const VTermColor& color,
                                 bool foreground) const
{
    if (VTERM_COLOR_IS_DEFAULT_FG(&color))
        return DEFAULT_FOREGROUND;
    if (VTERM_COLOR_IS_DEFAULT_BG(&color))
        return DEFAULT_BACKGROUND;

    Uint8 red = 255;
    Uint8 green = 255;
    Uint8 blue = 255;
    if (!terminal.ConvertColorToRGB(color, red, green, blue))
        return foreground ? DEFAULT_FOREGROUND : DEFAULT_BACKGROUND;
    return SDL_Color{red, green, blue, 255};
}

Renderer::Glyph* Renderer::GetGlyph(const GlyphKey& key)
{
    auto found = glyphs.find(key);
    if (found != glyphs.end())
        return &found->second;

    char utf8[VTERM_MAX_CHARS_PER_CELL * 4 + 1]{};
    char* output = utf8;
    for (std::uint32_t character : key.chars)
    {
        if (character == 0)
            break;
        AppendUTF8(character, output);
    }
    *output = '\0';

    const int originalStyle = TTF_GetFontStyle(font);
    int style = originalStyle & ~(TTF_STYLE_BOLD | TTF_STYLE_ITALIC);
    if (key.bold) style |= TTF_STYLE_BOLD;
    if (key.italic) style |= TTF_STYLE_ITALIC;
    TTF_SetFontStyle(font, style);
    SDL_Surface* surface = TTF_RenderUTF8_Blended(
        font, utf8, SDL_Color{255, 255, 255, 255});
    TTF_SetFontStyle(font, originalStyle);
    if (!surface)
        return nullptr;

    Glyph glyph;
    glyph.texture = SDL_CreateTextureFromSurface(renderer, surface);
    glyph.width = surface->w;
    glyph.height = surface->h;
    SDL_FreeSurface(surface);
    if (!glyph.texture)
        return nullptr;

    return &glyphs.emplace(key, glyph).first->second;
}

std::size_t Renderer::GlyphKeyHash::operator()(const GlyphKey& key) const noexcept
{
    std::size_t hash = (key.bold ? 1 : 0) | (key.italic ? 2 : 0);
    for (std::uint32_t character : key.chars)
        hash ^= static_cast<std::size_t>(character) + 0x9e3779b9 +
                (hash << 6) + (hash >> 2);
    return hash;
}
