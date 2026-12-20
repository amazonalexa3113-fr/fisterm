#include "Renderer.hpp"

#if defined(_WIN32)
#include <filesystem>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreText/CoreText.h>
#include <filesystem>
#else
#include <fontconfig/fontconfig.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace
{
constexpr SDL_Color DEFAULT_FOREGROUND{255, 255, 255, 255};
constexpr SDL_Color DEFAULT_BACKGROUND{0, 0, 0, 255};

constexpr SDL_Color TAB_BAR_BG{18, 18, 18, 255};
constexpr SDL_Color TAB_BAR_BORDER{48, 48, 48, 255};
constexpr SDL_Color TAB_SEPARATOR{42, 42, 42, 255};
constexpr SDL_Color TAB_ACTIVE_BG{38, 38, 38, 255};
constexpr SDL_Color TAB_ACTIVE_ACCENT{220, 220, 220, 255};
constexpr SDL_Color TAB_ACTIVE_TEXT{255, 255, 255, 255};
constexpr SDL_Color TAB_INACTIVE_TEXT{150, 150, 150, 255};

constexpr int TAB_BAR_VERTICAL_PADDING = 8;
constexpr int TAB_TEXT_PADDING = 8;

bool SameColor(SDL_Color a, SDL_Color b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

SDL_Color LerpColor(SDL_Color a, SDL_Color b, float t)
{
    auto lerp = [t](Uint8 from, Uint8 to) -> Uint8 {
        return static_cast<Uint8>(std::lround(
            static_cast<float>(from) +
            (static_cast<float>(to) - static_cast<float>(from)) * t));
    };
    return SDL_Color{
        lerp(a.r, b.r),
        lerp(a.g, b.g),
        lerp(a.b, b.b),
        lerp(a.a, b.a),
    };
}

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
    else if (codepoint <= 0x10FFFF)
    {
        *output++ = static_cast<char>(0xF0 | (codepoint >> 18));
        *output++ = static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
        *output++ = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
        *output++ = static_cast<char>(0x80 | (codepoint & 0x3F));
    }
}

void AppendUTF8String(std::uint32_t codepoint, std::string& out)
{
    char buf[4];
    char* p = buf;
    AppendUTF8(codepoint, p);
    out.append(buf, static_cast<std::size_t>(p - buf));
}

bool IsIgnorableClusterChar(std::uint32_t cp)
{
    return cp == 0xFE0E || cp == 0xFE0F || cp == 0x200D;
}

std::string ToLowerASCII(std::string s)
{
    for (char& c : s)
    {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool LooksLikeColorEmojiPath(const std::string& path)
{
    const std::string lower = ToLowerASCII(path);
    return lower.find("emoji") != std::string::npos;
}

std::vector<std::uint32_t> DecodeUTF8(const std::string& text)
{
    std::vector<std::uint32_t> codepoints;
    const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
    const std::size_t len = text.size();
    std::size_t i = 0;

    while (i < len)
    {
        const std::uint32_t b0 = bytes[i++];
        if (b0 < 0x80)
        {
            codepoints.push_back(b0);
        }
        else if ((b0 & 0xE0) == 0xC0 && i < len &&
                 (bytes[i] & 0xC0) == 0x80 && b0 >= 0xC2)
        {
            const std::uint32_t b1 = bytes[i++];
            codepoints.push_back(((b0 & 0x1F) << 6) | (b1 & 0x3F));
        }
        else if ((b0 & 0xF0) == 0xE0 && i + 1 < len &&
                 (bytes[i] & 0xC0) == 0x80 && (bytes[i + 1] & 0xC0) == 0x80)
        {
            const std::uint32_t b1 = bytes[i++];
            const std::uint32_t b2 = bytes[i++];
            const std::uint32_t cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
            if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF))
                codepoints.push_back(cp);
            else
                codepoints.push_back(0xFFFD);
        }
        else if ((b0 & 0xF8) == 0xF0 && i + 2 < len &&
                 (bytes[i] & 0xC0) == 0x80 && (bytes[i + 1] & 0xC0) == 0x80 &&
                 (bytes[i + 2] & 0xC0) == 0x80 && b0 <= 0xF4)
        {
            const std::uint32_t b1 = bytes[i++];
            const std::uint32_t b2 = bytes[i++];
            const std::uint32_t b3 = bytes[i++];
            const std::uint32_t cp =
                ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);
            codepoints.push_back(cp >= 0x10000 && cp <= 0x10FFFF ? cp : 0xFFFD);
        }
        else
        {
            codepoints.push_back(0xFFFD);
        }
    }
    return codepoints;
}

bool IsColorSurface(SDL_Surface* surface)
{
    if (!surface || surface->w <= 0 || surface->h <= 0 || !surface->pixels)
        return false;
    if (surface->format->BytesPerPixel != 4)
        return false;

    if (SDL_MUSTLOCK(surface) && SDL_LockSurface(surface) != 0)
        return false;

    bool hasColor = false;
    for (int y = 0; y < surface->h && !hasColor; ++y)
    {
        const auto* row = static_cast<const Uint8*>(surface->pixels) + y * surface->pitch;
        for (int x = 0; x < surface->w; ++x)
        {
            Uint32 pixel = 0;
            std::memcpy(&pixel, row + x * 4, 4);
            Uint8 r = 0, g = 0, b = 0, a = 0;
            SDL_GetRGBA(pixel, surface->format, &r, &g, &b, &a);
            if (a > 16 && (std::abs(static_cast<int>(r) - static_cast<int>(g)) > 8 ||
                           std::abs(static_cast<int>(g) - static_cast<int>(b)) > 8))
            {
                hasColor = true;
                break;
            }
        }
    }

    if (SDL_MUSTLOCK(surface))
        SDL_UnlockSurface(surface);
    return hasColor;
}

bool AllCodepointsProvided(
    TTF_Font* ttfFont,
    const std::array<std::uint32_t, VTERM_MAX_CHARS_PER_CELL>& chars)
{
    if (!ttfFont)
        return false;

    bool anyChecked = false;
    for (std::uint32_t cp : chars)
    {
        if (cp == 0)
            break;
        if (IsIgnorableClusterChar(cp))
            continue;
        anyChecked = true;
        if (TTF_GlyphIsProvided32(ttfFont, cp) == 0)
            return false;
    }
    return anyChecked;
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

float ComputeFadeOutFactor(Uint32 elapsedMs, Uint32 durationMs)
{
    if (durationMs == 0 || elapsedMs >= durationMs)
        return 0.0f;

    const float remaining = 1.0f -
        (static_cast<float>(elapsedMs) / static_cast<float>(durationMs));
    return std::clamp(remaining, 0.0f, 1.0f);
}

Uint8 ToAlphaByte(float value)
{
    return static_cast<Uint8>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

std::string TruncateUTF8ToWidth(TTF_Font* font, const std::string& text, int maxWidth)
{
    if (maxWidth <= 0 || text.empty())
        return {};

    int width = 0;
    if (TTF_SizeUTF8(font, text.c_str(), &width, nullptr) == 0 && width <= maxWidth)
        return text;

    static constexpr const char* ELLIPSIS = "...";
    int ellipsisWidth = 0;
    if (TTF_SizeUTF8(font, ELLIPSIS, &ellipsisWidth, nullptr) != 0 || ellipsisWidth > maxWidth)
        return {};

    std::string truncated = text;
    while (!truncated.empty())
    {
        // Pop one full UTF-8 codepoint.
        do
        {
            truncated.pop_back();
        } while (!truncated.empty() &&
                 (static_cast<unsigned char>(truncated.back()) & 0xC0) == 0x80);

        if (truncated.empty())
            break;

        const std::string candidate = truncated + ELLIPSIS;
        if (TTF_SizeUTF8(font, candidate.c_str(), &width, nullptr) == 0 && width <= maxWidth)
            return candidate;
    }

    return ELLIPSIS;
}
} // namespace

SDL_Color Renderer::ColorAnim::Evaluate(Uint32 now)
{
    if (!animating)
        return target;

    const Uint32 elapsed = now - startTicks;
    if (durationMs == 0 || elapsed >= durationMs)
    {
        animating = false;
        return target;
    }

    const float t = std::clamp(
        static_cast<float>(elapsed) / static_cast<float>(durationMs),
        0.0f, 1.0f);
    return LerpColor(start, target, t);
}

void Renderer::ColorAnim::SetTarget(SDL_Color newTarget, Uint32 now,
                                    Uint32 duration, bool snap)
{
    if (snap)
    {
        start = newTarget;
        target = newTarget;
        durationMs = 0;
        animating = false;
        return;
    }

    if (SameColor(target, newTarget))
        return;

    const SDL_Color current = Evaluate(now);
    if (SameColor(current, newTarget) || duration == 0)
    {
        start = newTarget;
        target = newTarget;
        durationMs = 0;
        animating = false;
        return;
    }

    start = current;
    target = newTarget;
    startTicks = now;
    durationMs = duration;
    animating = true;
}

float Renderer::ScalarAnim::Evaluate(Uint32 now)
{
    if (!animating)
        return target;

    const Uint32 elapsed = now - startTicks;
    if (durationMs == 0 || elapsed >= durationMs)
    {
        animating = false;
        return target;
    }

    const float t = std::clamp(
        static_cast<float>(elapsed) / static_cast<float>(durationMs),
        0.0f, 1.0f);
    return start + (target - start) * t;
}

void Renderer::ScalarAnim::SetTarget(float newTarget, Uint32 now,
                                     Uint32 duration, bool snap)
{
    if (snap)
    {
        start = newTarget;
        target = newTarget;
        durationMs = 0;
        animating = false;
        return;
    }

    if (std::abs(target - newTarget) < 0.001f)
        return;

    const float current = Evaluate(now);
    if (std::abs(current - newTarget) < 0.001f || duration == 0)
    {
        start = newTarget;
        target = newTarget;
        durationMs = 0;
        animating = false;
        return;
    }

    start = current;
    target = newTarget;
    startTicks = now;
    durationMs = duration;
    animating = true;
}

void Renderer::ScalarAnim::Restart(float from, float to, Uint32 now, Uint32 duration)
{
    if (std::abs(from - to) < 0.001f || duration == 0)
    {
        start = to;
        target = to;
        durationMs = 0;
        animating = false;
        return;
    }

    start = from;
    target = to;
    startTicks = now;
    durationMs = duration;
    animating = true;
}

Renderer::~Renderer()
{
    Shutdown();
}

bool Renderer::Initialize(SDL_Renderer* sdlRenderer, TTF_Font* sdlFont,
                          int fontPtSize, int glyphWidth, int glyphHeight)
{
    if (!sdlRenderer || !sdlFont || fontPtSize < 1 || glyphWidth < 1 || glyphHeight < 1)
        return false;

    Shutdown();
    renderer = sdlRenderer;
    font = sdlFont;
    fontSize = fontPtSize;
    cellWidth = glyphWidth;
    cellHeight = glyphHeight;
    tabBarHeight = cellHeight + TAB_BAR_VERTICAL_PADDING;
    return true;
}

void Renderer::CloseFallbackFonts()
{
    for (FallbackFont& fb : fallbackFonts)
    {
        if (fb.font)
            TTF_CloseFont(fb.font);
    }
    fallbackFonts.clear();
    candidateFallbackPaths.clear();
    failedFallbackKeys.clear();
    codepointFontCache.clear();
    fallbackCandidatesLoaded = false;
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
    CloseFallbackFonts();
    renderer = nullptr;
    font = nullptr;
    tabBarHeight = 0;
}

void Renderer::DestroyViewState(ViewState& viewState)
{
    if (viewState.tabTitleTexture)
    {
        SDL_DestroyTexture(viewState.tabTitleTexture);
        viewState.tabTitleTexture = nullptr;
    }
    viewState.cachedTabTitle.clear();
    viewState.cachedTabMaxWidth = -1;
    viewState.tabTitleWidth = 0;
    viewState.tabTitleHeight = 0;
    viewState.cellStates.clear();
    viewState.prevRows = 0;
    viewState.prevColumns = 0;
    viewState.animating = false;
    viewState.cursor = CursorAnim{};
}

int Renderer::GetTabBarHeight() const
{
    return tabBarHeight;
}

void Renderer::StartFadeOut(CellState& state, Uint32 now) const
{
    if (!state.hasText)
        return;

    bool stillFading = false;
    const Uint8 oldGlyphAlpha = state.hasVisibleGlyph
        ? (state.fadingIn
               ? ComputeFadeInAlpha(now - state.fadeInStartTicks, stillFading)
               : 255)
        : 0;
    const float oldUnderlineAlpha = state.underlineStyle != VTERM_UNDERLINE_OFF
        ? state.underlineAnim.Evaluate(now)
        : 0.0f;
    const float oldStrikeAlpha = state.strikeAnim.Evaluate(now);

    const float maxOpacity = std::max({
        static_cast<float>(oldGlyphAlpha) / 255.0f,
        oldUnderlineAlpha,
        oldStrikeAlpha,
    });

    if (maxOpacity > 0.004f)
    {
        FadingCell ghost{};
        ghost.key = state.key;
        ghost.foreground = state.fgAnim.Evaluate(now);
        ghost.width = state.width;
        ghost.underline = state.underlineStyle;
        ghost.strike = oldStrikeAlpha > 0.004f;
        ghost.startTicks = now;
        ghost.startAlpha = oldGlyphAlpha;
        ghost.startUnderlineAlpha = oldUnderlineAlpha;
        ghost.startStrikeAlpha = oldStrikeAlpha;
        ghost.durationMs = std::max<Uint32>(1, static_cast<Uint32>(
            std::lround(static_cast<float>(FADE_OUT_MS) * maxOpacity)));

        if (state.fadingOutCount >= MAX_FADING_OUT)
        {
            std::size_t faintestIdx = 0;
            float faintestOpacity = 2.0f;
            for (std::size_t i = 0; i < state.fadingOutCount; ++i)
            {
                const FadingCell& existing = state.fadingOut[i];
                const float factor = ComputeFadeOutFactor(
                    now - existing.startTicks, existing.durationMs);
                const float opacity = factor * std::max({
                    static_cast<float>(existing.startAlpha) / 255.0f,
                    existing.startUnderlineAlpha,
                    existing.startStrikeAlpha,
                });
                if (opacity < faintestOpacity)
                {
                    faintestOpacity = opacity;
                    faintestIdx = i;
                }
            }
            state.fadingOut[faintestIdx] = ghost;
        }
        else
        {
            state.fadingOut[state.fadingOutCount++] = ghost;
        }
    }

    state.hasText = false;
    state.hasVisibleGlyph = false;
    state.fadingIn = false;
    state.underlineStyle = VTERM_UNDERLINE_OFF;
    state.underlineAnim.SetTarget(0.0f, now, 0, true);
    state.strikeAnim.SetTarget(0.0f, now, 0, true);
}

void Renderer::DrawCellText(int row, int column, const GlyphKey& key,
                            SDL_Color foreground, Uint8 glyphAlpha, int span,
                            int underline, Uint8 underlineAlpha,
                            bool strike, Uint8 strikeAlpha)
{
    const int x = column * cellWidth;
    const int y = row * cellHeight;

    if (key.chars[0] != 0 && glyphAlpha > 0)
    {
        const Uint8 finalAlpha = static_cast<Uint8>(
            (static_cast<int>(foreground.a) * static_cast<int>(glyphAlpha)) / 255);
        if (finalAlpha > 0)
        {
            if (Glyph* glyph = GetGlyph(key))
            {
                if (glyph->isColor)
                    SDL_SetTextureColorMod(glyph->texture, 255, 255, 255);
                else
                    SDL_SetTextureColorMod(glyph->texture, foreground.r,
                                           foreground.g, foreground.b);
                SDL_SetTextureAlphaMod(glyph->texture, finalAlpha);

                SDL_Rect destination{x, y, glyph->width, glyph->height};
                const int maxW = cellWidth * span;
                const int maxH = cellHeight;
                if (glyph->fromFallback && (glyph->width > maxW || glyph->height > maxH) &&
                    glyph->width > 0 && glyph->height > 0 && maxW > 0 && maxH > 0)
                {
                    const float scale = std::min(
                        static_cast<float>(maxW) / static_cast<float>(glyph->width),
                        static_cast<float>(maxH) / static_cast<float>(glyph->height));
                    destination.w = std::max(
                        1, static_cast<int>(std::lround(static_cast<float>(glyph->width) * scale)));
                    destination.h = std::max(
                        1, static_cast<int>(std::lround(static_cast<float>(glyph->height) * scale)));
                    destination.x = x + (maxW - destination.w) / 2;
                    destination.y = y + (maxH - destination.h) / 2;
                }
                SDL_RenderCopy(renderer, glyph->texture, nullptr, &destination);
            }
        }
    }

    if (underline != VTERM_UNDERLINE_OFF && underlineAlpha > 0)
    {
        const Uint8 finalAlpha = static_cast<Uint8>(
            (static_cast<int>(foreground.a) * static_cast<int>(underlineAlpha)) / 255);
        if (finalAlpha > 0)
        {
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, foreground.r, foreground.g,
                                   foreground.b, finalAlpha);
            const int underlineY = y + cellHeight - 2;
            const int rightX = x + cellWidth * span - 1;
            SDL_RenderDrawLine(renderer, x, underlineY, rightX, underlineY);
            if (underline == VTERM_UNDERLINE_DOUBLE)
                SDL_RenderDrawLine(renderer, x, underlineY - 2, rightX, underlineY - 2);
            if (underline == VTERM_UNDERLINE_CURLY)
            {
                for (int dx = 0; dx < cellWidth * span; dx += 4)
                    SDL_RenderDrawLine(renderer, x + dx, underlineY - (dx / 2 % 2),
                                       std::min(x + dx + 2, rightX),
                                       underlineY - ((dx + 2) / 2 % 2));
            }
        }
    }

    if (strike && strikeAlpha > 0)
    {
        const Uint8 finalAlpha = static_cast<Uint8>(
            (static_cast<int>(foreground.a) * static_cast<int>(strikeAlpha)) / 255);
        if (finalAlpha > 0)
        {
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, foreground.r, foreground.g,
                                   foreground.b, finalAlpha);
            SDL_RenderDrawLine(renderer, x, y + cellHeight / 2,
                               x + cellWidth * span - 1, y + cellHeight / 2);
        }
    }
}

void Renderer::Render(Terminal& terminal, ViewState& viewState,
                      const TabRenderItem* tabs, std::size_t tabCount,
                      std::size_t activeTab)
{
    if (!renderer || !font)
        return;

    int outputWidth = 0;
    int outputHeight = 0;
    SDL_GetRendererOutputSize(renderer, &outputWidth, &outputHeight);
    if (outputWidth <= 0 || outputHeight <= 0)
        return;

    const int terminalAreaHeight = std::max(0, outputHeight - tabBarHeight);
    const int rows = terminal.GetRows();
    const int columns = terminal.GetColumns();
    const Uint32 now = SDL_GetTicks();

    bool snappedOnResize = false;
    if (rows != viewState.prevRows || columns != viewState.prevColumns)
    {
        snappedOnResize = viewState.prevRows > 0 && viewState.prevColumns > 0;
        const std::size_t count = static_cast<std::size_t>(std::max(0, rows * columns));
        viewState.cellStates.assign(count, CellState{});
        for (CellState& state : viewState.cellStates)
        {
            state.bgAnim.SetTarget(DEFAULT_BACKGROUND, now, 0, true);
            state.fgAnim.SetTarget(DEFAULT_FOREGROUND, now, 0, true);
        }
        viewState.prevRows = rows;
        viewState.prevColumns = columns;
    }

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, DEFAULT_BACKGROUND.r, DEFAULT_BACKGROUND.g,
                           DEFAULT_BACKGROUND.b, DEFAULT_BACKGROUND.a);
    SDL_RenderClear(renderer);

    const SDL_Rect terminalClip{0, 0, outputWidth, terminalAreaHeight};
    SDL_RenderSetClipRect(renderer, &terminalClip);

    bool anyAnimating = false;

    // Pass 1: update cell fade states and draw animated/non-default cell backgrounds.
    for (int row = 0; row < rows; ++row)
    {
        for (int column = 0; column < columns; ++column)
        {
            const std::size_t index = static_cast<std::size_t>(row * columns + column);
            CellState& state = viewState.cellStates[index];

            VTermScreenCell cell{};
            // chars[0] == (uint32_t)-1 marks the right half of a double-width char.
            if (!terminal.GetViewCell(row, column, cell) ||
                cell.chars[0] == static_cast<std::uint32_t>(-1))
            {
                if (!snappedOnResize)
                    StartFadeOut(state, now);
                else
                    state.hasText = false;
                state.bgAnim.SetTarget(DEFAULT_BACKGROUND, now, 0, true);
                state.bgSpan = 1;
                continue;
            }

            const int span = cell.width > 1 ? cell.width : 1;

            // Selected text is drawn inverted (flips again if already reversed).
            const bool inverted = (cell.attrs.reverse != 0) != terminal.IsSelected(row, column);
            const VTermColor& foregroundColor = inverted ? cell.bg : cell.fg;
            const VTermColor& backgroundColor = inverted ? cell.fg : cell.bg;

            const SDL_Color targetBg = ResolveColor(terminal, backgroundColor, false);
            const bool bgReturningToDefault = SameColor(targetBg, DEFAULT_BACKGROUND);
            state.bgAnim.SetTarget(
                targetBg, now, bgReturningToDefault ? FADE_OUT_MS : FADE_IN_MS,
                snappedOnResize);

            const SDL_Color currentBg = state.bgAnim.Evaluate(now);
            if (state.bgAnim.animating)
                anyAnimating = true;

            if (!bgReturningToDefault || !state.bgAnim.animating)
                state.bgSpan = std::max(1, span);

            if (!SameColor(currentBg, DEFAULT_BACKGROUND))
            {
                const int x = column * cellWidth;
                const int y = row * cellHeight;
                const int drawSpan = (bgReturningToDefault && state.bgAnim.animating)
                    ? state.bgSpan
                    : span;
                const int rectW = (column + drawSpan >= columns)
                    ? (outputWidth - x)
                    : (cellWidth * drawSpan);
                const int rectH = (row == rows - 1)
                    ? (terminalAreaHeight - y)
                    : cellHeight;

                if (rectW > 0 && rectH > 0)
                {
                    SDL_Rect cellRect{x, y, rectW, rectH};
                    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
                    SDL_SetRenderDrawColor(renderer, currentBg.r, currentBg.g,
                                           currentBg.b, currentBg.a);
                    SDL_RenderFillRect(renderer, &cellRect);
                }
            }

            const bool visibleGlyph = HasVisibleGlyph(cell);
            const bool visibleDecor = HasVisibleDecoration(cell);
            const bool hasText = visibleGlyph || visibleDecor;
            const bool underlineOn = !cell.attrs.conceal &&
                                     cell.attrs.underline != VTERM_UNDERLINE_OFF;
            const bool strikeOn = !cell.attrs.conceal && cell.attrs.strike != 0;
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
                                  (!hasText || state.key == currentKey) &&
                                  (state.hasVisibleGlyph == visibleGlyph);

            if (sameText)
            {
                if (hasText)
                {
                    state.width = span;
                    state.fgAnim.SetTarget(foreground, now, FADE_IN_MS, snappedOnResize);

                    if (underlineOn)
                        state.underlineStyle = cell.attrs.underline;
                    state.underlineAnim.SetTarget(
                        underlineOn ? 1.0f : 0.0f, now,
                        underlineOn ? FADE_IN_MS : FADE_OUT_MS, snappedOnResize);

                    state.strikeAnim.SetTarget(
                        strikeOn ? 1.0f : 0.0f, now,
                        strikeOn ? FADE_IN_MS : FADE_OUT_MS, snappedOnResize);
                }
                continue;
            }

            if (!snappedOnResize)
                StartFadeOut(state, now);

            state.hasText = hasText;
            state.hasVisibleGlyph = visibleGlyph;
            state.key = currentKey;
            state.width = span;
            state.fgAnim.SetTarget(foreground, now, FADE_IN_MS, true);
            state.fadeInStartTicks = now;
            state.fadingIn = !snappedOnResize && visibleGlyph;

            if (underlineOn)
            {
                state.underlineStyle = cell.attrs.underline;
                if (snappedOnResize)
                    state.underlineAnim.SetTarget(1.0f, now, 0, true);
                else
                    state.underlineAnim.Restart(0.0f, 1.0f, now, FADE_IN_MS);
            }
            else
            {
                state.underlineStyle = VTERM_UNDERLINE_OFF;
                state.underlineAnim.SetTarget(0.0f, now, 0, true);
            }

            if (strikeOn)
            {
                if (snappedOnResize)
                    state.strikeAnim.SetTarget(1.0f, now, 0, true);
                else
                    state.strikeAnim.Restart(0.0f, 1.0f, now, FADE_IN_MS);
            }
            else
            {
                state.strikeAnim.SetTarget(0.0f, now, 0, true);
            }
        }
    }

    // Pass 2: draw fading-out cells and current (possibly fading-in/color-transitioning) cells.
    for (int row = 0; row < rows; ++row)
    {
        for (int column = 0; column < columns; ++column)
        {
            const std::size_t index = static_cast<std::size_t>(row * columns + column);
            CellState& state = viewState.cellStates[index];

            std::uint8_t keep = 0;
            for (std::uint8_t i = 0; i < state.fadingOutCount; ++i)
            {
                FadingCell& ghost = state.fadingOut[i];
                const float factor = ComputeFadeOutFactor(
                    now - ghost.startTicks, ghost.durationMs);
                if (factor <= 0.001f)
                    continue;

                const Uint8 glyphAlpha = static_cast<Uint8>(
                    std::lround(static_cast<float>(ghost.startAlpha) * factor));
                const Uint8 underlineAlpha = ToAlphaByte(ghost.startUnderlineAlpha * factor);
                const Uint8 strikeAlpha = ToAlphaByte(ghost.startStrikeAlpha * factor);

                if (glyphAlpha > 0 || underlineAlpha > 0 || strikeAlpha > 0)
                {
                    DrawCellText(row, column, ghost.key, ghost.foreground,
                                 glyphAlpha, ghost.width,
                                 ghost.underline, underlineAlpha,
                                 ghost.strike, strikeAlpha);
                    anyAnimating = true;
                    if (keep != i)
                        state.fadingOut[keep] = ghost;
                    ++keep;
                }
            }
            state.fadingOutCount = keep;

            if (state.hasText)
            {
                const SDL_Color currentFg = state.fgAnim.Evaluate(now);
                if (state.fgAnim.animating)
                    anyAnimating = true;

                Uint8 glyphAlpha = 0;
                if (state.hasVisibleGlyph)
                {
                    glyphAlpha = 255;
                    if (state.fadingIn)
                    {
                        bool stillFading = false;
                        glyphAlpha = ComputeFadeInAlpha(now - state.fadeInStartTicks, stillFading);
                        state.fadingIn = stillFading;
                        if (stillFading)
                            anyAnimating = true;
                    }
                }

                const float underlineVal = state.underlineAnim.Evaluate(now);
                if (state.underlineAnim.animating)
                    anyAnimating = true;
                else if (underlineVal <= 0.001f && state.underlineStyle != VTERM_UNDERLINE_OFF)
                    state.underlineStyle = VTERM_UNDERLINE_OFF;

                const float strikeVal = state.strikeAnim.Evaluate(now);
                if (state.strikeAnim.animating)
                    anyAnimating = true;

                DrawCellText(row, column, state.key, currentFg, glyphAlpha, state.width,
                             state.underlineStyle, ToAlphaByte(underlineVal),
                             strikeVal > 0.004f, ToAlphaByte(strikeVal));
            }
        }
    }

    RenderCursor(terminal, viewState, rows, columns, terminalAreaHeight, now);
    viewState.animating = anyAnimating || viewState.cursor.animating;

    SDL_RenderSetClipRect(renderer, nullptr);
    RenderTabBar(tabs, tabCount, activeTab, outputWidth, outputHeight);

    SDL_RenderPresent(renderer);
    terminal.ClearDamage();
}

void Renderer::RenderCursor(const Terminal& terminal, ViewState& viewState,
                            int rows, int columns, int terminalAreaHeight, Uint32 now)
{
    CursorAnim& cursor = viewState.cursor;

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

    const int cursorX = cursorColumn * cellWidth;
    const int cursorY = cursorRow * cellHeight;
    const int cursorH = std::min(cellHeight, std::max(0, terminalAreaHeight - cursorY));
    if (cursorH <= 0)
        return;

    SDL_Rect cursorRect{cursorX, cursorY, cellWidth, cursorH};
    if (shape == VTERM_PROP_CURSORSHAPE_UNDERLINE)
    {
        cursorRect.y += cursorH - 2;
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

void Renderer::EnsureTabTitleTexture(ViewState& viewState, const std::string& title,
                                     bool active, int maxTextWidth)
{
    if (viewState.tabTitleTexture &&
        viewState.cachedTabTitle == title &&
        viewState.cachedTabActive == active &&
        viewState.cachedTabMaxWidth == maxTextWidth)
        return;

    if (viewState.tabTitleTexture)
    {
        SDL_DestroyTexture(viewState.tabTitleTexture);
        viewState.tabTitleTexture = nullptr;
    }

    viewState.cachedTabTitle = title;
    viewState.cachedTabActive = active;
    viewState.cachedTabMaxWidth = maxTextWidth;
    viewState.tabTitleWidth = 0;
    viewState.tabTitleHeight = 0;

    if (maxTextWidth <= 0)
        return;

    const std::string displayTitle = title.empty()
        ? std::string(Terminal::DEFAULT_TITLE)
        : title;
    const std::string label = TruncateUTF8ToWidth(font, displayTitle, maxTextWidth);
    if (label.empty())
        return;

    const SDL_Color textColor = active ? TAB_ACTIVE_TEXT : TAB_INACTIVE_TEXT;
    const std::vector<std::uint32_t> codepoints = DecodeUTF8(label);
    bool needsFallback = false;
    for (std::uint32_t cp : codepoints)
    {
        if (!IsIgnorableClusterChar(cp) && TTF_GlyphIsProvided32(font, cp) == 0)
        {
            needsFallback = true;
            break;
        }
    }

    SDL_Surface* surface = needsFallback
        ? RenderFallbackString(label, textColor)
        : TTF_RenderUTF8_Blended(font, label.c_str(), textColor);
    if (!surface)
        return;

    viewState.tabTitleTexture = SDL_CreateTextureFromSurface(renderer, surface);
    viewState.tabTitleWidth = surface->w;
    viewState.tabTitleHeight = surface->h;
    SDL_FreeSurface(surface);
}

SDL_Surface* Renderer::RenderFallbackString(const std::string& text, SDL_Color color)
{
    const std::vector<std::uint32_t> codepoints = DecodeUTF8(text);
    if (codepoints.empty())
        return nullptr;

    struct Piece
    {
        SDL_Surface* surface = nullptr;
        int destW = 0;
        int destH = 0;
    };

    std::vector<Piece> pieces;
    pieces.reserve(codepoints.size());
    int totalWidth = 0;
    int maxHeight = cellHeight;

    for (std::uint32_t cp : codepoints)
    {
        if (IsIgnorableClusterChar(cp))
            continue;

        TTF_Font* chosen = nullptr;
        bool fromFallback = false;
        if (TTF_GlyphIsProvided32(font, cp) != 0)
        {
            chosen = font;
        }
        else
        {
            const int idx = FindFallbackFontIndex(cp);
            if (idx >= 0)
            {
                chosen = fallbackFonts[static_cast<std::size_t>(idx)].font;
                fromFallback = true;
            }
        }
        if (!chosen)
            continue;

        std::string utf8;
        AppendUTF8String(cp, utf8);
        SDL_Surface* surf = TTF_RenderUTF8_Blended(chosen, utf8.c_str(), color);
        if (!surf)
            continue;

        Piece piece{};
        piece.surface = surf;
        piece.destW = surf->w;
        piece.destH = surf->h;
        if (fromFallback && surf->h > maxHeight && surf->h > 0)
        {
            const float scale = static_cast<float>(maxHeight) / static_cast<float>(surf->h);
            piece.destW = std::max(1, static_cast<int>(std::lround(static_cast<float>(surf->w) * scale)));
            piece.destH = maxHeight;
        }
        totalWidth += piece.destW;
        maxHeight = std::max(maxHeight, piece.destH);
        pieces.push_back(piece);
    }

    if (pieces.empty() || totalWidth <= 0 || maxHeight <= 0)
    {
        for (Piece& piece : pieces)
            SDL_FreeSurface(piece.surface);
        return nullptr;
    }

    SDL_Surface* combined = SDL_CreateRGBSurfaceWithFormat(
        0, totalWidth, maxHeight, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!combined)
    {
        for (Piece& piece : pieces)
            SDL_FreeSurface(piece.surface);
        return nullptr;
    }

    SDL_SetSurfaceBlendMode(combined, SDL_BLENDMODE_BLEND);
    int x = 0;
    for (Piece& piece : pieces)
    {
        SDL_SetSurfaceBlendMode(piece.surface, SDL_BLENDMODE_BLEND);
        SDL_Rect dest{x, (maxHeight - piece.destH) / 2, piece.destW, piece.destH};
        if (piece.destW == piece.surface->w && piece.destH == piece.surface->h)
            SDL_BlitSurface(piece.surface, nullptr, combined, &dest);
        else
            SDL_BlitScaled(piece.surface, nullptr, combined, &dest);
        x += piece.destW;
        SDL_FreeSurface(piece.surface);
    }

    return combined;
}

void Renderer::RenderTabBar(const TabRenderItem* tabs, std::size_t tabCount,
                            std::size_t activeTab, int outputWidth, int outputHeight)
{
    if (!tabs || tabCount == 0 || tabBarHeight <= 0 || outputWidth <= 0)
        return;

    const int barY = std::max(0, outputHeight - tabBarHeight);
    SDL_Rect barRect{0, barY, outputWidth, tabBarHeight};

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, TAB_BAR_BG.r, TAB_BAR_BG.g,
                           TAB_BAR_BG.b, TAB_BAR_BG.a);
    SDL_RenderFillRect(renderer, &barRect);

    // Top separator line between terminal grid and tab bar.
    SDL_SetRenderDrawColor(renderer, TAB_BAR_BORDER.r, TAB_BAR_BORDER.g,
                           TAB_BAR_BORDER.b, TAB_BAR_BORDER.a);
    SDL_RenderDrawLine(renderer, 0, barY, outputWidth - 1, barY);

    const int count = static_cast<int>(tabCount);
    const int baseWidth = outputWidth / count;
    const int extraPixels = outputWidth % count;

    int x = 0;
    for (int i = 0; i < count; ++i)
    {
        const int tabWidth = baseWidth + (i < extraPixels ? 1 : 0);
        const bool isActive = static_cast<std::size_t>(i) == activeTab;
        SDL_Rect tabRect{x, barY + 1, tabWidth, std::max(0, tabBarHeight - 1)};

        if (isActive && tabRect.h > 0)
        {
            SDL_SetRenderDrawColor(renderer, TAB_ACTIVE_BG.r, TAB_ACTIVE_BG.g,
                                   TAB_ACTIVE_BG.b, TAB_ACTIVE_BG.a);
            SDL_RenderFillRect(renderer, &tabRect);

            const int accentH = std::min(2, tabRect.h);
            SDL_Rect accentRect{x, barY + tabBarHeight - accentH, tabWidth, accentH};
            SDL_SetRenderDrawColor(renderer, TAB_ACTIVE_ACCENT.r, TAB_ACTIVE_ACCENT.g,
                                   TAB_ACTIVE_ACCENT.b, TAB_ACTIVE_ACCENT.a);
            SDL_RenderFillRect(renderer, &accentRect);
        }

        if (i > 0)
        {
            SDL_SetRenderDrawColor(renderer, TAB_SEPARATOR.r, TAB_SEPARATOR.g,
                                   TAB_SEPARATOR.b, TAB_SEPARATOR.a);
            SDL_RenderDrawLine(renderer, x, barY + 1, x, barY + tabBarHeight - 1);
        }

        const TabRenderItem& item = tabs[static_cast<std::size_t>(i)];
        if (item.title && item.viewState && tabWidth > TAB_TEXT_PADDING * 2)
        {
            const int maxTextWidth = tabWidth - TAB_TEXT_PADDING * 2;
            EnsureTabTitleTexture(*item.viewState, *item.title, isActive, maxTextWidth);
            if (item.viewState->tabTitleTexture)
            {
                const int textX = x + (tabWidth - item.viewState->tabTitleWidth) / 2;
                const int textY = barY + 1 +
                    (tabRect.h - item.viewState->tabTitleHeight) / 2;
                SDL_Rect clipRect{x + TAB_TEXT_PADDING, barY + 1,
                                  maxTextWidth, tabRect.h};
                SDL_RenderSetClipRect(renderer, &clipRect);
                SDL_Rect destRect{textX, textY,
                                  item.viewState->tabTitleWidth,
                                  item.viewState->tabTitleHeight};
                SDL_RenderCopy(renderer, item.viewState->tabTitleTexture,
                               nullptr, &destRect);
                SDL_RenderSetClipRect(renderer, nullptr);
            }
        }

        x += tabWidth;
    }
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

int Renderer::OpenFallbackFont(const std::string& path, int index, bool isColorEmoji)
{
    if (path.empty())
        return -1;

    for (std::size_t i = 0; i < fallbackFonts.size(); ++i)
    {
        if (fallbackFonts[i].path == path && fallbackFonts[i].index == index)
            return static_cast<int>(i);
    }

    const std::string key = path + "#" + std::to_string(index);
    if (failedFallbackKeys.find(key) != failedFallbackKeys.end())
        return -1;

    TTF_Font* opened = TTF_OpenFontIndex(path.c_str(), fontSize, index);
    if (!opened)
    {
        failedFallbackKeys.emplace(key, true);
        return -1;
    }

    FallbackFont entry{};
    entry.path = path;
    entry.index = index;
    entry.font = opened;
    entry.isColorEmoji = isColorEmoji || LooksLikeColorEmojiPath(path);
    fallbackFonts.push_back(std::move(entry));
    return static_cast<int>(fallbackFonts.size() - 1);
}

int Renderer::FindFallbackFontIndex(std::uint32_t codepoint)
{
    if (codepoint == 0)
        return -1;

    auto cached = codepointFontCache.find(codepoint);
    if (cached != codepointFontCache.end())
        return cached->second;

    if (font && TTF_GlyphIsProvided32(font, codepoint) != 0)
    {
        codepointFontCache.emplace(codepoint, -2);
        return -2;
    }

    for (std::size_t i = 0; i < fallbackFonts.size(); ++i)
    {
        if (fallbackFonts[i].font &&
            TTF_GlyphIsProvided32(fallbackFonts[i].font, codepoint) != 0)
        {
            const int idx = static_cast<int>(i);
            codepointFontCache.emplace(codepoint, idx);
            return idx;
        }
    }

    int foundIndex = -1;

#if defined(_WIN32)
    if (!fallbackCandidatesLoaded)
    {
        fallbackCandidatesLoaded = true;
        namespace fs = std::filesystem;
        std::error_code ec;

        auto addIfExists = [this, &ec](const fs::path& p) {
            if (fs::exists(p, ec))
                candidateFallbackPaths.push_back(p.string());
        };

        // Windows records installed font files in these registry keys. Enumerate
        // them so fallback follows the fonts actually installed on this machine.
        auto addRegistryFonts = [&addIfExists](HKEY root, const wchar_t* keyPath) {
            HKEY key = nullptr;
            if (RegOpenKeyExW(root, keyPath, 0, KEY_READ, &key) != ERROR_SUCCESS)
                return;
            for (DWORD valueIndex = 0;; ++valueIndex)
            {
                wchar_t valueName[512]{};
                wchar_t valueData[2048]{};
                DWORD nameSize = static_cast<DWORD>(std::size(valueName));
                DWORD dataSize = sizeof(valueData);
                DWORD type = 0;
                const LONG result = RegEnumValueW(key, valueIndex, valueName, &nameSize,
                    nullptr, &type, reinterpret_cast<BYTE*>(valueData), &dataSize);
                if (result != ERROR_SUCCESS)
                    break;
                if (type != REG_SZ && type != REG_EXPAND_SZ)
                    continue;
                std::wstring file(valueData);
                if (type == REG_EXPAND_SZ)
                {
                    wchar_t expanded[2048]{};
                    const DWORD count = ExpandEnvironmentStringsW(
                        file.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
                    if (count > 0 && count <= std::size(expanded))
                        file.assign(expanded);
                }
                fs::path path(file);
                if (!path.is_absolute())
                {
                    const wchar_t* windir = _wgetenv(L"WINDIR");
                    path = fs::path(windir && *windir ? windir : L"C:\\Windows") /
                           L"Fonts" / path;
                }
                addIfExists(path);
            }
            RegCloseKey(key);
        };
        addRegistryFonts(HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
        addRegistryFonts(HKEY_CURRENT_USER,
            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");

        if (const char* localAppData = std::getenv("LOCALAPPDATA"))
        {
            const fs::path userFonts = fs::path(localAppData) / "Microsoft" / "Windows" / "Fonts";
            for (const char* name : {
                     "NotoSansMono-Regular.ttf",
                     "NotoSans-Regular.ttf",
                     "NotoSansCJK-Regular.ttc",
                     "DejaVuSans.ttf",
                     "NotoColorEmoji.ttf"})
                addIfExists(userFonts / name);
        }

        const char* winDir = std::getenv("WINDIR");
        const fs::path sysFonts = fs::path(winDir && *winDir ? winDir : "C:\\Windows") / "Fonts";
        for (const char* name : {
                 "seguisym.ttf",
                 "segoeui.ttf",
                 "Nirmala.ttf",
                 "YuGothR.ttc",
                 "msgothic.ttc",
                 "meiryo.ttc",
                 "msyh.ttc",
                 "simsun.ttc",
                 "malgun.ttf",
                 "arialuni.ttf",
                 "seguiemj.ttf",
                 "DejaVuSans.ttf"})
            addIfExists(sysFonts / name);
    }

    for (const std::string& path : candidateFallbackPaths)
    {
        const int idx = OpenFallbackFont(path, 0, LooksLikeColorEmojiPath(path));
        if (idx >= 0 && TTF_GlyphIsProvided32(fallbackFonts[static_cast<std::size_t>(idx)].font, codepoint) != 0)
        {
            foundIndex = idx;
            break;
        }
    }
#elif defined(__APPLE__)
    if (CTFontRef baseFont = CTFontCreateUIFontForLanguage(
            kCTFontUIFontUserFixedPitch, static_cast<CGFloat>(fontSize), nullptr))
    {
        std::string utf8;
        AppendUTF8String(codepoint, utf8);
        if (CFStringRef cfStr = CFStringCreateWithBytes(
                kCFAllocatorDefault,
                reinterpret_cast<const UInt8*>(utf8.data()),
                static_cast<CFIndex>(utf8.size()),
                kCFStringEncodingUTF8,
                false))
        {
            if (CTFontRef matched = CTFontCreateForString(
                    baseFont, cfStr, CFRangeMake(0, CFStringGetLength(cfStr))))
            {
                if (CFURLRef url = static_cast<CFURLRef>(
                        CTFontCopyAttribute(matched, kCTFontURLAttribute)))
                {
                    char pathBuf[4096]{};
                    if (CFURLGetFileSystemRepresentation(
                            url, true, reinterpret_cast<UInt8*>(pathBuf), sizeof(pathBuf)))
                    {
                        const std::string path(pathBuf);
                        const int idx = OpenFallbackFont(path, 0, LooksLikeColorEmojiPath(path));
                        if (idx >= 0 &&
                            TTF_GlyphIsProvided32(
                                fallbackFonts[static_cast<std::size_t>(idx)].font, codepoint) != 0)
                            foundIndex = idx;
                    }
                    CFRelease(url);
                }
                CFRelease(matched);
            }
            CFRelease(cfStr);
        }
        CFRelease(baseFont);
    }

    if (foundIndex < 0)
    {
        if (!fallbackCandidatesLoaded)
        {
            fallbackCandidatesLoaded = true;
            namespace fs = std::filesystem;
            std::error_code ec;
            for (const char* path : {
                     "/System/Library/Fonts/Apple Symbols.ttf",
                     "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
                     "/System/Library/Fonts/Apple Color Emoji.ttc"})
            {
                if (fs::exists(path, ec))
                    candidateFallbackPaths.emplace_back(path);
            }
        }
        for (const std::string& path : candidateFallbackPaths)
        {
            const int idx = OpenFallbackFont(path, 0, LooksLikeColorEmojiPath(path));
            if (idx >= 0 &&
                TTF_GlyphIsProvided32(
                    fallbackFonts[static_cast<std::size_t>(idx)].font, codepoint) != 0)
            {
                foundIndex = idx;
                break;
            }
        }
    }
#else
    FcPattern* pattern = FcPatternCreate();
    FcCharSet* charset = FcCharSetCreate();
    if (pattern && charset)
    {
        FcCharSetAddChar(charset, codepoint);
        FcPatternAddCharSet(pattern, FC_CHARSET, charset);
        FcPatternAddBool(pattern, FC_SCALABLE, FcTrue);
        FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
        FcDefaultSubstitute(pattern);

        auto tryPattern = [this, codepoint](FcPattern* match) -> int {
            FcChar8* file = nullptr;
            int faceIndex = 0;
            FcBool isColor = FcFalse;
            if (FcPatternGetString(match, FC_FILE, 0, &file) != FcResultMatch || !file)
                return -1;
            FcPatternGetInteger(match, FC_INDEX, 0, &faceIndex);
            FcPatternGetBool(match, FC_COLOR, 0, &isColor);

            const std::string path(reinterpret_cast<const char*>(file));
            const int idx = OpenFallbackFont(path, faceIndex, isColor == FcTrue);
            if (idx >= 0 &&
                TTF_GlyphIsProvided32(
                    fallbackFonts[static_cast<std::size_t>(idx)].font, codepoint) != 0)
                return idx;
            return -1;
        };

        FcResult result = FcResultMatch;
        if (FcPattern* best = FcFontMatch(nullptr, pattern, &result))
        {
            foundIndex = tryPattern(best);
            FcPatternDestroy(best);
        }

        if (foundIndex < 0)
        {
            FcResult sortResult = FcResultMatch;
            if (FcFontSet* set = FcFontSort(nullptr, pattern, FcTrue, nullptr, &sortResult))
            {
                const int limit = std::min(set->nfont, 24);
                for (int i = 0; i < limit && foundIndex < 0; ++i)
                    foundIndex = tryPattern(set->fonts[i]);
                FcFontSetDestroy(set);
            }
        }
    }
    if (charset)
        FcCharSetDestroy(charset);
    if (pattern)
        FcPatternDestroy(pattern);
#endif

    codepointFontCache.emplace(codepoint, foundIndex);
    return foundIndex;
}

TTF_Font* Renderer::SelectFontForCell(
    const std::array<std::uint32_t, VTERM_MAX_CHARS_PER_CELL>& chars,
    bool& fromFallback, bool& isColorEmoji)
{
    fromFallback = false;
    isColorEmoji = false;

    if (!font || chars[0] == 0)
        return nullptr;

    if (AllCodepointsProvided(font, chars))
        return font;

    // Prefer an already-opened fallback font that covers the entire cluster.
    for (const FallbackFont& fb : fallbackFonts)
    {
        if (AllCodepointsProvided(fb.font, chars))
        {
            fromFallback = true;
            isColorEmoji = fb.isColorEmoji;
            return fb.font;
        }
    }

    // Otherwise discover a fallback font for the base codepoint.
    const int idx = FindFallbackFontIndex(chars[0]);
    if (idx == -2)
        return font;
    if (idx >= 0)
    {
        const FallbackFont& fb = fallbackFonts[static_cast<std::size_t>(idx)];
        fromFallback = true;
        isColorEmoji = fb.isColorEmoji;
        return fb.font;
    }

    return nullptr;
}

Renderer::Glyph* Renderer::GetGlyph(const GlyphKey& key)
{
    auto found = glyphs.find(key);
    if (found != glyphs.end())
        return found->second.texture ? &found->second : nullptr;

    bool fromFallback = false;
    bool isColorEmoji = false;
    TTF_Font* chosenFont = SelectFontForCell(key.chars, fromFallback, isColorEmoji);
    if (!chosenFont)
    {
        // Cache misses so unsupported codepoints don't re-query font discovery every frame.
        Glyph empty{};
        glyphs.emplace(key, empty);
        return nullptr;
    }

    char utf8[VTERM_MAX_CHARS_PER_CELL * 4 + 1]{};
    char* output = utf8;
    for (std::uint32_t character : key.chars)
    {
        if (character == 0)
            break;
        AppendUTF8(character, output);
    }
    *output = '\0';

    SDL_Surface* surface = nullptr;
    const int originalStyle = TTF_GetFontStyle(chosenFont);
    int style = originalStyle & ~(TTF_STYLE_BOLD | TTF_STYLE_ITALIC);
    if (!isColorEmoji)
    {
        if (key.bold) style |= TTF_STYLE_BOLD;
        if (key.italic) style |= TTF_STYLE_ITALIC;
    }
    if (style != originalStyle)
        TTF_SetFontStyle(chosenFont, style);
    surface = TTF_RenderUTF8_Blended(
        chosenFont, utf8, SDL_Color{255, 255, 255, 255});
    if (!surface && style != TTF_STYLE_NORMAL)
    {
        TTF_SetFontStyle(chosenFont, TTF_STYLE_NORMAL);
        surface = TTF_RenderUTF8_Blended(
            chosenFont, utf8, SDL_Color{255, 255, 255, 255});
    }
    if (style != originalStyle)
        TTF_SetFontStyle(chosenFont, originalStyle);

    if (!surface)
    {
        Glyph empty{};
        glyphs.emplace(key, empty);
        return nullptr;
    }

    const bool detectedColor = isColorEmoji || (fromFallback && IsColorSurface(surface));

    Glyph glyph{};
    glyph.texture = SDL_CreateTextureFromSurface(renderer, surface);
    glyph.width = surface->w;
    glyph.height = surface->h;
    glyph.fromFallback = fromFallback;
    glyph.isColor = detectedColor;
    SDL_FreeSurface(surface);

    auto [it, inserted] = glyphs.emplace(key, glyph);
    (void)inserted;
    return it->second.texture ? &it->second : nullptr;
}

std::size_t Renderer::GlyphKeyHash::operator()(const GlyphKey& key) const noexcept
{
    std::size_t hash = (key.bold ? 1 : 0) | (key.italic ? 2 : 0);
    for (std::uint32_t character : key.chars)
        hash ^= static_cast<std::size_t>(character) + 0x9e3779b9 +
                (hash << 6) + (hash >> 2);
    return hash;
}
