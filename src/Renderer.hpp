#pragma once

#include "Terminal.hpp"

#include <SDL.h>
#include <SDL_ttf.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class Renderer
{
public:
    static constexpr Uint32 FADE_IN_MS = 125;  // fade-in duration in milliseconds
    static constexpr Uint32 FADE_OUT_MS = 300; // fade-out duration in milliseconds

    struct ViewState;

    struct TabRenderItem
    {
        const std::string* title = nullptr;
        ViewState* viewState = nullptr;
    };

    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool Initialize(SDL_Renderer* renderer, TTF_Font* font,
                    int fontSize, int cellWidth, int cellHeight);
    void Shutdown();
    void DestroyViewState(ViewState& viewState);

    int GetTabBarHeight() const;
    void Render(Terminal& terminal, ViewState& viewState,
                const TabRenderItem* tabs, std::size_t tabCount,
                std::size_t activeTab);

private:
    static constexpr std::size_t MAX_FADING_OUT = 2;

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
        bool fromFallback = false;
        bool isColor = false;
    };

    struct FallbackFont
    {
        std::string path;
        int index = 0;
        TTF_Font* font = nullptr;
        bool isColorEmoji = false;
    };

    struct ColorAnim
    {
        SDL_Color start{0, 0, 0, 255};
        SDL_Color target{0, 0, 0, 255};
        Uint32 startTicks = 0;
        Uint32 durationMs = 0;
        bool animating = false;

        SDL_Color Evaluate(Uint32 now);
        void SetTarget(SDL_Color newTarget, Uint32 now, Uint32 duration, bool snap);
    };

    struct ScalarAnim
    {
        float start = 0.0f;
        float target = 0.0f;
        Uint32 startTicks = 0;
        Uint32 durationMs = 0;
        bool animating = false;

        float Evaluate(Uint32 now);
        void SetTarget(float newTarget, Uint32 now, Uint32 duration, bool snap);
        void Restart(float from, float to, Uint32 now, Uint32 duration);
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
        float startUnderlineAlpha = 0.0f;
        float startStrikeAlpha = 0.0f;
    };

    struct CellState
    {
        bool hasText = false;
        bool hasVisibleGlyph = false;
        GlyphKey key{};
        ColorAnim bgAnim;
        ColorAnim fgAnim;
        int width = 1;
        int bgSpan = 1;
        int underlineStyle = VTERM_UNDERLINE_OFF;
        ScalarAnim underlineAnim;
        ScalarAnim strikeAnim;
        Uint32 fadeInStartTicks = 0;
        bool fadingIn = false;
        std::array<FadingCell, MAX_FADING_OUT> fadingOut{};
        std::uint8_t fadingOutCount = 0;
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

public:
    struct ViewState
    {
        int prevRows = 0;
        int prevColumns = 0;
        bool animating = false;
        CursorAnim cursor;
        std::vector<CellState> cellStates;

        // Cached tab label texture (owned by Renderer; release via DestroyViewState).
        std::string cachedTabTitle;
        bool cachedTabActive = false;
        int cachedTabMaxWidth = -1;
        SDL_Texture* tabTitleTexture = nullptr;
        int tabTitleWidth = 0;
        int tabTitleHeight = 0;
    };

private:
    SDL_Color ResolveColor(const Terminal& terminal, const VTermColor& color,
                           bool foreground) const;
    Glyph* GetGlyph(const GlyphKey& key);
    TTF_Font* SelectFontForCell(
        const std::array<std::uint32_t, VTERM_MAX_CHARS_PER_CELL>& chars,
        bool& fromFallback, bool& isColorEmoji);
    int FindFallbackFontIndex(std::uint32_t codepoint);
    int OpenFallbackFont(const std::string& path, int index, bool isColorEmoji);
    void CloseFallbackFonts();
    void EnsureTabTitleTexture(ViewState& viewState, const std::string& title,
                               bool active, int maxTextWidth);
    SDL_Surface* RenderFallbackString(const std::string& text, SDL_Color color);
    void StartFadeOut(CellState& state, Uint32 now) const;
    void DrawCellText(int row, int column, const GlyphKey& key,
                      SDL_Color foreground, Uint8 glyphAlpha, int span,
                      int underline, Uint8 underlineAlpha,
                      bool strike, Uint8 strikeAlpha);
    void RenderCursor(const Terminal& terminal, ViewState& viewState,
                      int rows, int columns, int terminalAreaHeight, Uint32 now);
    void RenderTabBar(const TabRenderItem* tabs, std::size_t tabCount,
                      std::size_t activeTab, int outputWidth, int outputHeight);

    SDL_Renderer* renderer = nullptr;
    TTF_Font* font = nullptr;
    int fontSize = 14;
    int cellWidth = 0;
    int cellHeight = 0;
    int tabBarHeight = 0;
    std::vector<FallbackFont> fallbackFonts;
    std::vector<std::string> candidateFallbackPaths;
    std::unordered_map<std::string, bool> failedFallbackKeys;
    std::unordered_map<std::uint32_t, int> codepointFontCache;
    bool fallbackCandidatesLoaded = false;
    std::unordered_map<GlyphKey, Glyph, GlyphKeyHash> glyphs;
};
