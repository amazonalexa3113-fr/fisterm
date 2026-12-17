#pragma once

#include "Terminal.hpp"

#include <SDL.h>
#include <SDL_ttf.h>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

class Renderer
{
public:
    static constexpr Uint32 FADE_IN_MS = 100; // fade in duration in milleseconds
    static constexpr Uint32 FADE_OUT_MS = 300; // fade out duration in milleseconds

    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool Initialize(SDL_Renderer* renderer, TTF_Font* font, int padding,
                    int cellWidth, int cellHeight);
    void Shutdown();
    void Render(Terminal& terminal);
    bool IsAnimating() const;

private:
    struct GlyphKey
    {
        std::array<std::uint32_t, VTERM_MAX_CHARS_PER_CELL> chars{};
        bool bold = false;
        bool italic = false;

        bool operator==(const GlyphKey&) const = default;
    };

    struct GlyphKeyHash
    {
        std::size_t operator()(const GlyphKey& key) const noexcept;
    };

    struct Glyph
    {
        SDL_Texture* texture = nullptr;
        int width = 0;
        int height = 0;
    };

    struct FadingCell
    {
        GlyphKey key{};
        SDL_Color foreground{255, 255, 255, 255};
        int width = 1;
        int underline = VTERM_UNDERLINE_OFF;
        bool strike = false;
        Uint32 startTicks = 0;
        Uint32 durationMs = FADE_OUT_MS;
        Uint8 startAlpha = 255;
    };

    struct CellState
    {
        bool hasText = false;
        GlyphKey key{};
        SDL_Color foreground{255, 255, 255, 255};
        int width = 1;
        int underline = VTERM_UNDERLINE_OFF;
        bool strike = false;
        Uint32 fadeInStartTicks = 0;
        bool fadingIn = false;
        std::vector<FadingCell> fadingOut;
    };

    struct CursorAnim
    {
        bool initialized = false;
        bool targetVisible = false;
        float startAlpha = 0.0f;
        float currentAlpha = 0.0f;
        Uint32 startTicks = 0;
        Uint32 durationMs = 0;
        bool animating = false;
    };

    SDL_Color ResolveColor(const Terminal& terminal, const VTermColor& color,
                           bool foreground) const;
    Glyph* GetGlyph(const GlyphKey& key);
    void StartFadeOut(CellState& state, Uint32 now) const;
    void DrawCellText(int row, int column, const GlyphKey& key,
                      SDL_Color foreground, Uint8 alpha, int span,
                      int underline, bool strike);
    void RenderCursor(const Terminal& terminal, int rows, int columns, Uint32 now);

    SDL_Renderer* renderer = nullptr;
    TTF_Font* font = nullptr;
    int padding = 0;
    int cellWidth = 0;
    int cellHeight = 0;
    int prevRows = 0;
    int prevColumns = 0;
    bool animating = false;
    CursorAnim cursor;
    std::vector<CellState> cellStates;
    std::unordered_map<GlyphKey, Glyph, GlyphKeyHash> glyphs;
};
