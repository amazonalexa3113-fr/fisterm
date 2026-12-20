#include <SDL.h>
#include <SDL_ttf.h>

#if defined(_WIN32)
#include <filesystem>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreText/CoreText.h>
#include <filesystem>
#else
#include <fontconfig/fontconfig.h>
#endif

#include "PTY.hpp"
#include "Renderer.hpp"
#include "Terminal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

constexpr int INITIAL_WIDTH = 960;
constexpr int INITIAL_HEIGHT = 600;
constexpr int FONT_SIZE = 14;
constexpr int WHEEL_LINES = 3;
constexpr int MAX_READS_PER_FRAME = 64; // so `cat hugefile` can't starve the UI

std::vector<std::uint32_t> decodeTextInput(const char* text)
{
    std::vector<std::uint32_t> result;
    const auto* bytes = reinterpret_cast<const unsigned char*>(text);
    const std::size_t length = std::strlen(text);
    for (std::size_t i = 0; i < length;)
    {
        const unsigned char first = bytes[i++];
        if (first < 0x80)
        {
            result.push_back(first);
            continue;
        }
        unsigned count = 0;
        std::uint32_t cp = 0;
        if (first >= 0xC2 && first <= 0xDF) { count = 1; cp = first & 0x1F; }
        else if (first >= 0xE0 && first <= 0xEF) { count = 2; cp = first & 0x0F; }
        else if (first >= 0xF0 && first <= 0xF4) { count = 3; cp = first & 0x07; }
        else { result.push_back(0xFFFD); continue; }

        const std::size_t start = i;
        bool valid = i + count <= length;
        for (unsigned n = 0; valid && n < count; ++n)
        {
            const unsigned char next = bytes[i + n];
            valid = (next & 0xC0) == 0x80 &&
                !(n == 0 && ((first == 0xE0 && next < 0xA0) ||
                             (first == 0xED && next >= 0xA0) ||
                             (first == 0xF0 && next < 0x90) ||
                             (first == 0xF4 && next >= 0x90)));
            if (valid)
                cp = (cp << 6) | (next & 0x3F);
        }
        if (!valid)
        {
            result.push_back(0xFFFD);
            i = start;
        }
        else
        {
            result.push_back(cp);
            i += count;
        }
    }
    return result;
}

struct Tab
{
    Terminal terminal;
    PTY pty;
    Renderer::ViewState viewState;
    std::string lastTitle = Terminal::DEFAULT_TITLE;
    bool selecting = false; // left button held, dragging a selection
    bool mouseButtonReported = false;
    Uint32 cursorBlinkPhase = 0;
};

struct App
{
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    TTF_Font* font = nullptr;
    Renderer display;

    std::vector<std::unique_ptr<Tab>> tabs;
    std::vector<Renderer::TabRenderItem> tabRenderItems;
    std::size_t activeTabIndex = 0;

    int cellWidth = 10;
    int cellHeight = 20;
    std::string windowTitle = Terminal::DEFAULT_TITLE;

    bool running = true;
    bool needRedraw = true;
};

#if defined(_WIN32)
std::string findSystemFont()
{
    namespace fs = std::filesystem;
    std::error_code ec;

    if (const char* localAppData = std::getenv("LOCALAPPDATA"))
    {
        const fs::path userFonts = fs::path(localAppData) / "Microsoft" / "Windows" / "Fonts";
        for (const char* name : {"CascadiaMono.ttf", "CascadiaCode.ttf"})
        {
            const fs::path candidate = userFonts / name;
            if (fs::exists(candidate, ec))
                return candidate.string();
        }
    }

    const char* winDir = std::getenv("WINDIR");
    const fs::path systemFonts = fs::path(winDir && *winDir ? winDir : "C:\\Windows") / "Fonts";
    for (const char* name : {"consola.ttf", "lucon.ttf", "cour.ttf"})
    {
        const fs::path candidate = systemFonts / name;
        if (fs::exists(candidate, ec))
            return candidate.string();
    }

    return {};
}
#elif defined(__APPLE__)
std::string findSystemFont()
{
    if (CTFontRef ctFont = CTFontCreateUIFontForLanguage(kCTFontUIFontUserFixedPitch, 0.0, nullptr))
    {
        std::string resolved;
        if (CFURLRef url = static_cast<CFURLRef>(CTFontCopyAttribute(ctFont, kCTFontURLAttribute)))
        {
            char buffer[4096]{};
            if (CFURLGetFileSystemRepresentation(url, true,
                    reinterpret_cast<UInt8*>(buffer), sizeof(buffer)))
                resolved = buffer;
            CFRelease(url);
        }
        CFRelease(ctFont);
        if (!resolved.empty())
            return resolved;
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    for (const char* path : {
             "/System/Library/Fonts/Menlo.ttc",
             "/System/Library/Fonts/SFNSMono.ttf",
             "/System/Library/Fonts/Monaco.ttf",
             "/Library/Fonts/Courier New.ttf"})
    {
        if (fs::exists(path, ec))
            return path;
    }

    return {};
}
#else
std::string findSystemFont()
{
    FcPattern* pattern = FcPatternCreate();
    FcPatternAddString(pattern, FC_FAMILY,
                       reinterpret_cast<const FcChar8*>("monospace"));
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);

    FcResult result;
    FcPattern* match = FcFontMatch(nullptr, pattern, &result);

    std::string path;
    if (match)
    {
        FcChar8* file = nullptr;
        if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch)
            path = reinterpret_cast<const char*>(file);
        FcPatternDestroy(match);
    }

    FcPatternDestroy(pattern);
    return path;
}
#endif

const char* getDefaultShell()
{
#ifdef _WIN32
    const char* shell = std::getenv("COMSPEC");
    return (shell && *shell) ? shell : "cmd.exe";
#else
    const char* shell = std::getenv("SHELL");
    return (shell && *shell) ? shell : "/bin/sh";
#endif
}

Tab* getActiveTab(App& app)
{
    if (app.tabs.empty() || app.activeTabIndex >= app.tabs.size())
        return nullptr;
    return app.tabs[app.activeTabIndex].get();
}

const Tab* getActiveTab(const App& app)
{
    if (app.tabs.empty() || app.activeTabIndex >= app.tabs.size())
        return nullptr;
    return app.tabs[app.activeTabIndex].get();
}

void getOutputSize(const App& app, int& width, int& height)
{
    width = 0;
    height = 0;
    if (app.renderer && SDL_GetRendererOutputSize(app.renderer, &width, &height) == 0 &&
        width > 0 && height > 0)
        return;
    SDL_GetWindowSize(app.window, &width, &height);
}

int getTerminalAreaHeight(const App& app, int outputHeight)
{
    return std::max(0, outputHeight - app.display.GetTabBarHeight());
}

void computeGrid(const App& app, int& columns, int& rows)
{
    int width = 0;
    int height = 0;
    getOutputSize(app, width, height);
    const int terminalHeight = getTerminalAreaHeight(app, height);
    columns = std::max(1, width / app.cellWidth);
    rows = std::max(1, terminalHeight / app.cellHeight);
}

void syncTabSize(const App& app, Tab& tab)
{
    int columns = 0;
    int rows = 0;
    computeGrid(app, columns, rows);
    if (rows != tab.terminal.GetRows() || columns != tab.terminal.GetColumns())
    {
        tab.terminal.Resize(rows, columns);
        tab.pty.Resize(columns, rows);
    }
}

void updateSize(App& app)
{
    if (Tab* tab = getActiveTab(app))
        syncTabSize(app, *tab);
    app.needRedraw = true;
}

void updateWindowTitle(App& app, const std::string& title)
{
    const std::string& effectiveTitle = title.empty()
        ? std::string(Terminal::DEFAULT_TITLE)
        : title;
    if (effectiveTitle != app.windowTitle)
    {
        app.windowTitle = effectiveTitle;
        SDL_SetWindowTitle(app.window, app.windowTitle.c_str());
    }
}

void syncTitles(App& app)
{
    for (std::size_t i = 0; i < app.tabs.size(); ++i)
    {
        Tab& tab = *app.tabs[i];
        const std::string& title = tab.terminal.GetTitle();
        if (title != tab.lastTitle)
        {
            tab.lastTitle = title;
            app.needRedraw = true;
        }
        if (i == app.activeTabIndex)
            updateWindowTitle(app, title);
    }
}

bool createTab(App& app, bool makeActive)
{
    int columns = 80;
    int rows = 24;
    computeGrid(app, columns, rows);

    auto tab = std::make_unique<Tab>();
    Tab* tabPtr = tab.get();

    if (!tab->terminal.Initialize(rows, columns, [tabPtr](const char* data, size_t size) {
            tabPtr->pty.Write(data, size);
        }))
        return false;

    if (!tab->pty.Start(getDefaultShell(), columns, rows))
    {
        tab->terminal.Shutdown();
        return false;
    }

    tab->lastTitle = tab->terminal.GetTitle();
    app.tabs.push_back(std::move(tab));

    if (makeActive)
    {
        if (app.tabs.size() > 1 && app.activeTabIndex < app.tabs.size() - 1)
            app.tabs[app.activeTabIndex]->selecting = false;
        app.activeTabIndex = app.tabs.size() - 1;
        updateWindowTitle(app, app.tabs[app.activeTabIndex]->terminal.GetTitle());
    }

    app.needRedraw = true;
    return true;
}

void closeTab(App& app, std::size_t index)
{
    if (index >= app.tabs.size())
        return;

    Tab& target = *app.tabs[index];
    target.pty.Stop();
    target.terminal.Shutdown();
    app.display.DestroyViewState(target.viewState);
    app.tabs.erase(app.tabs.begin() + static_cast<std::ptrdiff_t>(index));

    if (app.tabs.empty())
    {
        app.activeTabIndex = 0;
        app.running = false;
        return;
    }

    if (index < app.activeTabIndex)
        --app.activeTabIndex;
    else if (app.activeTabIndex >= app.tabs.size())
        app.activeTabIndex = app.tabs.size() - 1;

    Tab& nextActive = *app.tabs[app.activeTabIndex];
    syncTabSize(app, nextActive);
    updateWindowTitle(app, nextActive.terminal.GetTitle());
    app.needRedraw = true;
}

void switchTab(App& app, std::size_t nextIndex)
{
    if (nextIndex >= app.tabs.size() || nextIndex == app.activeTabIndex)
        return;

    if (Tab* prev = getActiveTab(app))
        prev->selecting = false;

    app.activeTabIndex = nextIndex;
    Tab& active = *app.tabs[app.activeTabIndex];
    syncTabSize(app, active);
    updateWindowTitle(app, active.terminal.GetTitle());
    app.needRedraw = true;
}

bool tabIndexAt(const App& app, int x, int y, std::size_t& outIndex)
{
    if (app.tabs.empty())
        return false;

    int width = 0;
    int height = 0;
    getOutputSize(app, width, height);
    const int terminalHeight = getTerminalAreaHeight(app, height);

    if (x < 0 || x >= width || y < terminalHeight || y >= height)
        return false;

    const int count = static_cast<int>(app.tabs.size());
    const int baseWidth = width / count;
    const int extraPixels = width % count;

    int tabX = 0;
    for (int i = 0; i < count; ++i)
    {
        const int tabWidth = baseWidth + (i < extraPixels ? 1 : 0);
        if (x >= tabX && x < tabX + tabWidth)
        {
            outIndex = static_cast<std::size_t>(i);
            return true;
        }
        tabX += tabWidth;
    }

    return false;
}

VTermModifier toVTermMods(Uint16 sdlMods)
{
    int mods = VTERM_MOD_NONE;
    if (sdlMods & KMOD_SHIFT) mods |= VTERM_MOD_SHIFT;
    if (sdlMods & KMOD_ALT)   mods |= VTERM_MOD_ALT;
    if (sdlMods & KMOD_CTRL)  mods |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(mods);
}

// Returns the control byte for Ctrl+<key>, or -1.
int controlChar(SDL_Keycode code)
{
    if (code >= SDLK_a && code <= SDLK_z)
        return code - SDLK_a + 1;

    switch (code)
    {
        case SDLK_SPACE:
        case SDLK_AT:           return 0;
        case SDLK_LEFTBRACKET:  return 27;
        case SDLK_BACKSLASH:    return 28;
        case SDLK_RIGHTBRACKET: return 29;
        case SDLK_CARET:        return 30;
        case SDLK_UNDERSCORE:
        case SDLK_SLASH:        return 31;
        default:                return -1;
    }
}

bool mapSpecialKey(SDL_Keycode code, VTermKey& out)
{
    if (code >= SDLK_F1 && code <= SDLK_F12)
    {
        out = static_cast<VTermKey>(VTERM_KEY_FUNCTION(1 + (code - SDLK_F1)));
        return true;
    }

    switch (code)
    {
        case SDLK_RETURN:
        case SDLK_KP_ENTER: out = VTERM_KEY_ENTER; return true;
        case SDLK_TAB:      out = VTERM_KEY_TAB; return true;
        case SDLK_BACKSPACE:out = VTERM_KEY_BACKSPACE; return true;
        case SDLK_ESCAPE:   out = VTERM_KEY_ESCAPE; return true;
        case SDLK_UP:       out = VTERM_KEY_UP; return true;
        case SDLK_DOWN:     out = VTERM_KEY_DOWN; return true;
        case SDLK_LEFT:     out = VTERM_KEY_LEFT; return true;
        case SDLK_RIGHT:    out = VTERM_KEY_RIGHT; return true;
        case SDLK_INSERT:   out = VTERM_KEY_INS; return true;
        case SDLK_DELETE:   out = VTERM_KEY_DEL; return true;
        case SDLK_HOME:     out = VTERM_KEY_HOME; return true;
        case SDLK_END:      out = VTERM_KEY_END; return true;
        case SDLK_PAGEUP:   out = VTERM_KEY_PAGEUP; return true;
        case SDLK_PAGEDOWN: out = VTERM_KEY_PAGEDOWN; return true;
        case SDLK_KP_0: out = VTERM_KEY_KP_0; return true;
        case SDLK_KP_1: out = VTERM_KEY_KP_1; return true;
        case SDLK_KP_2: out = VTERM_KEY_KP_2; return true;
        case SDLK_KP_3: out = VTERM_KEY_KP_3; return true;
        case SDLK_KP_4: out = VTERM_KEY_KP_4; return true;
        case SDLK_KP_5: out = VTERM_KEY_KP_5; return true;
        case SDLK_KP_6: out = VTERM_KEY_KP_6; return true;
        case SDLK_KP_7: out = VTERM_KEY_KP_7; return true;
        case SDLK_KP_8: out = VTERM_KEY_KP_8; return true;
        case SDLK_KP_9: out = VTERM_KEY_KP_9; return true;
        case SDLK_KP_MULTIPLY: out = VTERM_KEY_KP_MULT; return true;
        case SDLK_KP_PLUS: out = VTERM_KEY_KP_PLUS; return true;
        case SDLK_KP_COMMA: out = VTERM_KEY_KP_COMMA; return true;
        case SDLK_KP_MINUS: out = VTERM_KEY_KP_MINUS; return true;
        case SDLK_KP_PERIOD: out = VTERM_KEY_KP_PERIOD; return true;
        case SDLK_KP_DIVIDE: out = VTERM_KEY_KP_DIVIDE; return true;
        case SDLK_KP_EQUALS: out = VTERM_KEY_KP_EQUAL; return true;
        default: return false;
    }
}

#ifdef __APPLE__
constexpr bool ALT_SENDS_ESC = false; // Option composes characters on macOS
#else
constexpr bool ALT_SENDS_ESC = true;
#endif

void cellAt(const Tab& tab, const App& app, int x, int y, int& row, int& column)
{
    const int maxRow = std::max(0, tab.terminal.GetRows() - 1);
    const int maxCol = std::max(0, tab.terminal.GetColumns() - 1);
    row = y < 0 ? 0 : std::clamp(y / app.cellHeight, 0, maxRow);
    column = x < 0 ? 0 : std::clamp(x / app.cellWidth, 0, maxCol);
}

void copySelection(Tab& tab)
{
    const std::string text = tab.terminal.GetSelectedText();
    if (!text.empty())
        SDL_SetClipboardText(text.c_str());
    tab.terminal.ClearSelection();
}

void pasteClipboard(Tab& tab)
{
    if (!SDL_HasClipboardText())
        return;

    if (char* text = SDL_GetClipboardText())
    {
        tab.terminal.Paste(text);
        SDL_free(text);
    }
}

void handleKey(App& app, const SDL_KeyboardEvent& key)
{
    const SDL_Keycode code = key.keysym.sym;
    const Uint16 mods = key.keysym.mod;
    const bool ctrl = (mods & KMOD_CTRL) != 0;
    const bool shift = (mods & KMOD_SHIFT) != 0;

    // Tab management shortcuts (handled before terminal forwarding).
    if (ctrl && shift && code == SDLK_t)
    {
        createTab(app, true);
        return;
    }
    if (ctrl && shift && code == SDLK_w)
    {
        closeTab(app, app.activeTabIndex);
        return;
    }
    if (ctrl && code == SDLK_TAB)
    {
        if (app.tabs.size() > 1)
        {
            const std::size_t count = app.tabs.size();
            const std::size_t next = shift
                ? (app.activeTabIndex + count - 1) % count
                : (app.activeTabIndex + 1) % count;
            switchTab(app, next);
        }
        return;
    }

    Tab* tab = getActiveTab(app);
    if (!tab)
        return;

    // Shift+PageUp/PageDown scroll the view instead of going to the program.
    if (shift && (code == SDLK_PAGEUP || code == SDLK_PAGEDOWN))
    {
        const int page = std::max(1, tab->terminal.GetRows() - 1);
        tab->terminal.ScrollView(code == SDLK_PAGEUP ? page : -page);
        return;
    }

    // Copy: Ctrl+C with a selection (or Ctrl+Shift+C; Cmd+C on macOS). Without
    // a selection, plain Ctrl+C still falls through and sends ^C to the program.
    const bool cmd = (mods & KMOD_GUI) != 0;
#ifdef __APPLE__
    if (cmd && code == SDLK_c)
    {
        if (tab->terminal.HasSelection())
            copySelection(*tab);
        return;
    }
    if (cmd && code == SDLK_v)
    {
        pasteClipboard(*tab);
        return;
    }
#else
    (void)cmd;
#endif

    if (ctrl && code == SDLK_c)
    {
        if (tab->terminal.HasSelection())
        {
            copySelection(*tab);
            return;
        }
        if (shift)
            return;
    }

    // Paste: Ctrl+V, Ctrl+Shift+V or Shift+Insert.
    if ((ctrl && code == SDLK_v) || (shift && code == SDLK_INSERT))
    {
        pasteClipboard(*tab);
        return;
    }

    VTermKey special;
    if (mapSpecialKey(code, special))
    {
        tab->terminal.ClearSelection();
        tab->terminal.ScrollToBottom();
        tab->terminal.KeyboardKey(special, toVTermMods(mods));
        return;
    }

    const bool alt = (mods & KMOD_ALT) && ALT_SENDS_ESC;

    if (ctrl)
    {
        char bytes[2];
        std::size_t length = 0;

        if (alt)
            bytes[length++] = '\033';

        const int control = controlChar(code);
        if (control < 0)
            return;
        bytes[length++] = static_cast<char>(control);

        tab->terminal.ClearSelection();
        tab->terminal.ScrollToBottom();
        tab->terminal.SendInput(bytes, length);
    }
}

void handleEvent(App& app, const SDL_Event& event)
{
    switch (event.type)
    {
        case SDL_QUIT:
            app.running = false;
            break;

        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                updateSize(app);
            app.needRedraw = true;
            break;

        case SDL_MOUSEWHEEL:
        {
            Tab* tab = getActiveTab(app);
            if (!tab)
                break;
            if (tab->terminal.IsMouseReporting() && !(SDL_GetModState() & KMOD_SHIFT))
            {
                const int direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED
                    ? -event.wheel.y : event.wheel.y;
                const int button = direction > 0 ? 4 : 5;
                int mouseX = 0, mouseY = 0, row = 0, column = 0;
                SDL_GetMouseState(&mouseX, &mouseY);
                cellAt(*tab, app, mouseX, mouseY, row, column);
                tab->terminal.MouseMove(row, column, toVTermMods(SDL_GetModState()));
                for (int i = 0; i < std::abs(direction); ++i)
                    tab->terminal.MouseButton(button, true, toVTermMods(SDL_GetModState()));
            }
            else
            {
                tab->terminal.ScrollView((event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED
                    ? -event.wheel.y : event.wheel.y) * WHEEL_LINES);
            }
            break;
        }

        case SDL_MOUSEBUTTONDOWN:
        {
            if (event.button.button == SDL_BUTTON_LEFT)
            {
                std::size_t clickedTab = 0;
                if (tabIndexAt(app, event.button.x, event.button.y, clickedTab))
                {
                    switchTab(app, clickedTab);
                    break;
                }
            }

            Tab* tab = getActiveTab(app);
            if (!tab)
                break;

            int width = 0;
            int height = 0;
            getOutputSize(app, width, height);
            if (event.button.y >= getTerminalAreaHeight(app, height))
                break;

            const Uint16 mods = SDL_GetModState();
            if (tab->terminal.IsMouseReporting() && !(mods & KMOD_SHIFT))
            {
                const int button = event.button.button == SDL_BUTTON_LEFT ? 1 :
                    event.button.button == SDL_BUTTON_MIDDLE ? 2 :
                    event.button.button == SDL_BUTTON_RIGHT ? 3 : 0;
                if (button)
                {
                    int row, column;
                    cellAt(*tab, app, event.button.x, event.button.y, row, column);
                    tab->terminal.MouseMove(row, column, toVTermMods(mods));
                    tab->terminal.MouseButton(button, true, toVTermMods(mods));
                    tab->mouseButtonReported = true;
                    break;
                }
            }
            if (event.button.button != SDL_BUTTON_LEFT)
                break;

            int row = 0;
            int column = 0;
            cellAt(*tab, app, event.button.x, event.button.y, row, column);
            tab->selecting = true;
            tab->terminal.BeginSelection(row, column);
            break;
        }

        case SDL_MOUSEMOTION:
        {
            Tab* tab = getActiveTab(app);
            if (!tab)
                break;

            int width = 0;
            int height = 0;
            getOutputSize(app, width, height);
            const int terminalHeight = getTerminalAreaHeight(app, height);

            if (tab->terminal.IsMouseReporting() && !(SDL_GetModState() & KMOD_SHIFT) &&
                !tab->selecting)
            {
                if (event.motion.y < terminalHeight)
                {
                    int row, column;
                    cellAt(*tab, app, event.motion.x, event.motion.y, row, column);
                    tab->terminal.MouseMove(row, column, toVTermMods(SDL_GetModState()));
                }
                break;
            }
            if (!tab->selecting || !(event.motion.state & SDL_BUTTON_LMASK))
                break;

            // Dragging past the top/bottom edge of the terminal grid scrolls history.
            if (event.motion.y < 0)
                tab->terminal.ScrollView(1);
            else if (event.motion.y >= terminalHeight)
                tab->terminal.ScrollView(-1);

            int row = 0;
            int column = 0;
            cellAt(*tab, app, event.motion.x, std::min(event.motion.y, std::max(0, terminalHeight - 1)),
                   row, column);
            tab->terminal.UpdateSelection(row, column);
            break;
        }

        case SDL_MOUSEBUTTONUP:
        {
            Tab* tab = getActiveTab(app);
            if (!tab)
                break;

            const Uint16 mods = SDL_GetModState();
            if (tab->mouseButtonReported)
            {
                const int button = event.button.button == SDL_BUTTON_LEFT ? 1 :
                    event.button.button == SDL_BUTTON_MIDDLE ? 2 :
                    event.button.button == SDL_BUTTON_RIGHT ? 3 : 0;
                if (button)
                {
                    int row, column;
                    cellAt(*tab, app, event.button.x, event.button.y, row, column);
                    tab->terminal.MouseMove(row, column, toVTermMods(mods));
                    tab->terminal.MouseButton(button, false, toVTermMods(mods));
                }
                tab->mouseButtonReported = false;
            }
            else if (event.button.button == SDL_BUTTON_LEFT)
            {
                tab->selecting = false;
            }
            break;
        }

        case SDL_TEXTINPUT:
        {
            // Control combinations are handled in handleKey; printable text arrives here.
            const Uint16 mods = SDL_GetModState();
            if (mods & KMOD_CTRL)
                break;

            Tab* tab = getActiveTab(app);
            if (!tab)
                break;

            tab->terminal.ClearSelection();
            tab->terminal.ScrollToBottom();
            for (const std::uint32_t codepoint : decodeTextInput(event.text.text))
            {
                tab->terminal.KeyboardUnicode(codepoint,
                    (mods & KMOD_ALT) && ALT_SENDS_ESC
                        ? toVTermMods(mods) : VTERM_MOD_NONE);
            }
            break;
        }

        case SDL_KEYDOWN:
            handleKey(app, event.key);
            break;

        default:
            break;
    }
}

void cleanup(App& app)
{
    for (auto& tab : app.tabs)
    {
        if (!tab)
            continue;
        tab->pty.Stop();
        tab->terminal.Shutdown();
        app.display.DestroyViewState(tab->viewState);
    }
    app.tabs.clear();
    app.tabRenderItems.clear();
    app.display.Shutdown();

    if (app.font)
        TTF_CloseFont(app.font);
    if (app.renderer)
        SDL_DestroyRenderer(app.renderer);
    if (app.window)
        SDL_DestroyWindow(app.window);

    TTF_Quit();
    SDL_Quit();
#if !defined(_WIN32) && !defined(__APPLE__)
    FcFini();
#endif
}

int fail(App& app, const char* message)
{
    std::cerr << message << '\n';
    cleanup(app);
    return 1;
}

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    App app;

#if !defined(_WIN32) && !defined(__APPLE__)
    if (!FcInit())
    {
        std::cerr << "Fontconfig initialization failed\n";
        return 1;
    }
#endif

    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        return fail(app, SDL_GetError());

    if (TTF_Init() != 0)
        return fail(app, TTF_GetError());

    app.window = SDL_CreateWindow(
        Terminal::DEFAULT_TITLE,
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        INITIAL_WIDTH, INITIAL_HEIGHT,
        SDL_WINDOW_RESIZABLE);
    if (!app.window)
        return fail(app, SDL_GetError());

    app.renderer = SDL_CreateRenderer(
        app.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app.renderer)
        app.renderer = SDL_CreateRenderer(app.window, -1, SDL_RENDERER_SOFTWARE);
    if (!app.renderer)
        return fail(app, SDL_GetError());

    const std::string fontPath = findSystemFont();
    if (fontPath.empty())
        return fail(app, "Could not resolve system monospace font");

    app.font = TTF_OpenFont(fontPath.c_str(), FONT_SIZE);
    if (!app.font)
        return fail(app, TTF_GetError());

    TTF_SizeUTF8(app.font, "M", &app.cellWidth, nullptr);
    app.cellHeight = TTF_FontLineSkip(app.font);
    app.cellWidth = std::max(1, app.cellWidth);
    app.cellHeight = std::max(1, app.cellHeight);

    if (!app.display.Initialize(app.renderer, app.font, FONT_SIZE,
                                app.cellWidth, app.cellHeight))
        return fail(app, "Failed to initialize renderer");

    if (!createTab(app, true))
        return fail(app, "Failed to initialize terminal tab");

    SDL_StartTextInput();

    char buffer[8192];

    while (app.running)
    {
        const Tab* currentActive = getActiveTab(app);
        const bool isAnimating = currentActive && currentActive->viewState.animating;

        // Sleep until something happens (or 4 ms while fading, 10 ms idle).
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, isAnimating ? 4 : 10))
        {
            do
            {
                handleEvent(app, event);
            } while (SDL_PollEvent(&event));
        }

        // Read PTY output for all tabs so background shells don't stall and titles stay fresh.
        for (std::size_t t = 0; t < app.tabs.size(); ++t)
        {
            Tab& tab = *app.tabs[t];
            for (int i = 0; i < MAX_READS_PER_FRAME; ++i)
            {
                const std::ptrdiff_t count = tab.pty.Read(buffer, sizeof(buffer));
                if (count <= 0)
                    break;
                tab.terminal.ReceiveOutput(buffer, static_cast<size_t>(count));
            }
            tab.pty.Flush();
        }

        // Close any tabs whose shell has exited.
        for (std::size_t t = app.tabs.size(); t > 0; --t)
        {
            const std::size_t idx = t - 1;
            if (!app.tabs[idx]->pty.IsRunning())
                closeTab(app, idx);
        }

        if (!app.running)
            break;

        syncTitles(app);

        Tab* active = getActiveTab(app);
        if (!active)
        {
            app.running = false;
            break;
        }

        if (active->terminal.IsCursorVisible() && active->terminal.IsCursorBlinking())
        {
            int cursorRow = 0;
            int cursorColumn = 0;
            active->terminal.GetCursor(cursorRow, cursorColumn);
            cursorRow += active->terminal.GetViewOffset();
            if (cursorRow >= 0 && cursorRow < active->terminal.GetRows() &&
                cursorColumn >= 0 && cursorColumn < active->terminal.GetColumns())
            {
                const Uint32 phase = SDL_GetTicks() / 500;
                if (phase != active->cursorBlinkPhase)
                {
                    active->cursorBlinkPhase = phase;
                    app.needRedraw = true;
                }
            }
        }

        if (app.needRedraw || active->terminal.HasDamage() || active->viewState.animating)
        {
            app.tabRenderItems.resize(app.tabs.size());
            for (std::size_t i = 0; i < app.tabs.size(); ++i)
            {
                app.tabRenderItems[i].title = &app.tabs[i]->terminal.GetTitle();
                app.tabRenderItems[i].viewState = &app.tabs[i]->viewState;
            }
            app.display.Render(active->terminal, active->viewState,
                               app.tabRenderItems.data(),
                               app.tabRenderItems.size(),
                               app.activeTabIndex);
            app.needRedraw = false;
        }
    }

    SDL_StopTextInput();
    cleanup(app);
    return 0;
}
