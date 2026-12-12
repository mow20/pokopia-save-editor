// PokoEdit — Pokopia save editor for Switch 2.
// UI style inspired by PKForge (dark cobalt theme, list + detail, hint bar).
//
// This file draws and maps input. The pure logic (cursor, auto-repeat,
// search, diff, wrapping, dialog keys, touch gestures, settings) lives in
// ui_state.cpp and is covered by tests/ui_test.cpp. Saving, backups and
// restores are in save.cpp / backup.cpp and are unchanged by the UI.

#include <switch.h>

#include <SDL.h>
#include <SDL_ttf.h>

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <csetjmp>  // libjpeg error recovery (tab_photos.inc)
#include <jpeglib.h>

#include "backup.hpp"
#include "feature_diff.hpp"
#include "features.hpp"
#include "game_data.hpp"
#include "i18n.hpp"
#include "log.hpp"
#include "photo.hpp"
#include "save.hpp"
#include "ui_state.hpp"
#include "zip.hpp"

static_assert(ui::kA == HidNpadButton_A && ui::kB == HidNpadButton_B &&
                  ui::kX == HidNpadButton_X && ui::kY == HidNpadButton_Y &&
                  ui::kL == HidNpadButton_L && ui::kR == HidNpadButton_R &&
                  ui::kZL == HidNpadButton_ZL && ui::kZR == HidNpadButton_ZR &&
                  ui::kPlus == HidNpadButton_Plus && ui::kMinus == HidNpadButton_Minus &&
                  ui::kLeft == HidNpadButton_Left && ui::kUp == HidNpadButton_Up &&
                  ui::kRight == HidNpadButton_Right && ui::kDown == HidNpadButton_Down &&
                  ui::kStickLLeft == HidNpadButton_StickLLeft &&
                  ui::kStickLUp == HidNpadButton_StickLUp &&
                  ui::kStickLRight == HidNpadButton_StickLRight &&
                  ui::kStickLDown == HidNpadButton_StickLDown,
              "ui button bits must match libnx");

namespace {

using ui::kA;
using ui::kB;
using ui::kDown;
using ui::kL;
using ui::kLeft;
using ui::kMinus;
using ui::kPlus;
using ui::kR;
using ui::kRight;
using ui::kUp;
using ui::kX;
using ui::kY;
using ui::kZL;
using ui::kZR;

constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr int kTopBar = 72;
constexpr int kHintBar = 52;
constexpr int kStatusH = 30;
constexpr int kRowHeight = 46;
constexpr int kContentTop = kTopBar + 92;
constexpr int kContentBottom = kHeight - kHintBar - kStatusH - 6;
constexpr const char* kBackupDir = "sdmc:/switch/PokoEdit/backups";
constexpr const char* kSettingsPath = "sdmc:/switch/PokoEdit/settings.ini";
constexpr int kMainSlots = ui::kMainSlots;
constexpr uint64_t kRepeatMask = kUp | kDown | kLeft | kRight | kL | kR;

const SDL_Color kDeep{0x17, 0x1B, 0x32, 0xFF};
const SDL_Color kDeck{0x1B, 0x24, 0x47, 0xFF};
const SDL_Color kWell{0x04, 0x1F, 0x46, 0xFF};
const SDL_Color kCyan{0x42, 0xBF, 0xE8, 0xFF};
const SDL_Color kInk{0xF4, 0xF8, 0xFF, 0xFF};
const SDL_Color kSoft{0xA8, 0xBA, 0xDC, 0xFF};
const SDL_Color kDim{0x8F, 0xA3, 0xC8, 0xFF};
const SDL_Color kOff{0x55, 0x63, 0x80, 0xFF};
const SDL_Color kWarn{0xFF, 0xB4, 0x5A, 0xFF};
const SDL_Color kGood{0x7C, 0xE0, 0x8A, 0xFF};
const SDL_Color kBad{0xF0, 0x74, 0x74, 0xFF};
const SDL_Color kShade{0x03, 0x08, 0x16, 0xE6};

enum class Level { Info, Ok, Warn, Error };

struct Fonts {
    PlFontData shared{};
    bool pl_ready = false;
    TTF_Font* small = nullptr;
    TTF_Font* body = nullptr;
    TTF_Font* title = nullptr;
};

// Glyphs the shared font may lack; replaced by ASCII when missing.
struct Glyphs {
    bool arrows = true;  // → ← ↑ ↓
    bool times = true;   // ×
    bool bullet = true;  // •
    bool ellipsis = true;
    bool dash = true;    // —
    bool quotes = true;  // « »
    bool minus = true;   // − (U+2212)
};

struct App {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    Fonts fonts;
    Glyphs glyphs;
    std::vector<std::string> item_names;
    std::vector<std::string> folded_names;
    std::vector<bool> ambiguous_ids;  // name shared with another id
    std::string status;
    Level status_level = Level::Info;
    Uint32 status_until = 0;
    ui::Settings settings;
    bool touch_ready = false;
    bool swallow_input = false;  // after a keyboard/blocking call
};

App g;
bool g_catalog_ok = false;

// Touch screen activation, shared by SDL's driver (through the wrapper below)
// and the settings menu. Done at most once, and only while the setting is on.
struct TouchInit {
    bool wanted = true;  // settings.touch, known before SDL_Init
    bool tried = false;
    bool ok = false;
} g_touch_init;

// Activates the touch screen once (ActivateTouchScreen, as nx2-flow does).
// Never aborts: a refusal only leaves touch off.
bool touch_activate() {
    if (!g_touch_init.wanted) return false;
    if (g_touch_init.tried) return g_touch_init.ok;
    g_touch_init.tried = true;
    const u64 aruid = appletGetAppletResourceUserId();
    const Result rc =
        serviceDispatchIn(hidGetServiceSession(), 11, aruid, .in_send_pid = true);
    g_touch_init.ok = R_SUCCEEDED(rc);
    log_printf("touch activate: rc=0x%x", rc);
    return g_touch_init.ok;
}

// ---------------------------------------------------------------- touch hits

// LFeat/LFeat2: the main and secondary list of the active feature tab
// (tab_*.inc), resolved through that tab's *_nav().
enum ListId { LNone, LBrowser, LInventory, LPicker, LBackups, LMenu, LDialog, LModal, LFeat, LFeat2, LCount };
enum HitKind { HitButton, HitRow, HitTab };

struct Hit {
    SDL_Rect rect;
    HitKind kind;
    int list = LNone;
    int index = 0;
    uint64_t button = 0;
};

std::vector<Hit> g_hits;       // being drawn this frame
std::vector<Hit> g_prev_hits;  // what is on screen (used by touch input)

struct Geom {
    int visible = 1;
    int row_h = kRowHeight;
};
Geom g_geom[LCount];

void add_hit(int x, int y, int w, int h, HitKind kind, int list, int index, uint64_t button) {
    g_hits.push_back(Hit{SDL_Rect{x, y, w, h}, kind, list, index, button});
}

// ---------------------------------------------------------------- drawing

void set_color(SDL_Renderer* r, SDL_Color c) { SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a); }

void fill_rect(int x, int y, int w, int h, SDL_Color c) {
    set_color(g.renderer, c);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderFillRect(g.renderer, &rect);
}

void stroke_rect(int x, int y, int w, int h, SDL_Color c) {
    set_color(g.renderer, c);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderDrawRect(g.renderer, &rect);
}

void replace_all(std::string& text, const char* from, const char* to) {
    const size_t n = std::strlen(from);
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, n, to);
        pos += std::strlen(to);
    }
}

std::string glyph_safe(const std::string& in) {
    const Glyphs& gl = g.glyphs;
    if (gl.arrows && gl.times && gl.bullet && gl.ellipsis && gl.dash && gl.quotes && gl.minus)
        return in;
    std::string text = in;
    if (!gl.arrows) {
        replace_all(text, "\xE2\x86\x92", "->");
        replace_all(text, "\xE2\x86\x90", "<-");
        replace_all(text, "\xE2\x86\x91", "^");
        replace_all(text, "\xE2\x86\x93", "v");
    }
    if (!gl.times) replace_all(text, "\xC3\x97", "x");
    if (!gl.minus) replace_all(text, "\xE2\x88\x92", "-");
    if (!gl.bullet) replace_all(text, "\xE2\x80\xA2", "*");
    if (!gl.ellipsis) replace_all(text, "\xE2\x80\xA6", "...");
    if (!gl.dash) replace_all(text, "\xE2\x80\x94", "-");
    if (!gl.quotes) {
        replace_all(text, "\xC2\xAB", "\"");
        replace_all(text, "\xC2\xBB", "\"");
    }
    return text;
}

int text_width(TTF_Font* font, const std::string& text) {
    if (!font || text.empty()) return 0;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(font, glyph_safe(text).c_str(), &w, &h) != 0) return 0;
    return w;
}

ui::Measure measure_of(TTF_Font* font) {
    return [font](const std::string& text) { return text_width(font, text); };
}

void draw_text(TTF_Font* font, int x, int y, SDL_Color color, const std::string& text) {
    if (!font || text.empty()) return;
    SDL_Surface* surface = TTF_RenderUTF8_Blended(font, glyph_safe(text).c_str(), color);
    if (!surface) return;
    SDL_Texture* texture = SDL_CreateTextureFromSurface(g.renderer, surface);
    SDL_Rect dst{x, y, surface->w, surface->h};
    SDL_RenderCopy(g.renderer, texture, nullptr, &dst);
    SDL_DestroyTexture(texture);
    SDL_FreeSurface(surface);
}

// Draws text cut to max_width (with "…").
void draw_fit(TTF_Font* font, int x, int y, int max_width, SDL_Color color,
              const std::string& text) {
    draw_text(font, x, y, color, ui::fit_text(text, max_width, measure_of(font)));
}

void draw_right(TTF_Font* font, int right, int y, SDL_Color color, const std::string& text) {
    draw_text(font, right - text_width(font, text), y, color, text);
}

struct Line {
    std::string text;
    SDL_Color color;
};

struct TextBox {
    std::vector<Line> lines;  // already wrapped
    int scroll = 0;
};

TextBox g_dialog_box;  // save/restore dialogs (one open at a time)
TextBox g_modal_box;

std::vector<Line> wrap_lines(const std::vector<Line>& source, TTF_Font* font, int width) {
    std::vector<Line> out;
    for (const Line& line : source)
        for (const std::string& piece : ui::wrap_text(line.text, width, measure_of(font)))
            out.push_back(Line{piece, line.color});
    return out;
}

// Draws a scrollable text box and records its geometry for touch/scroll.
void draw_textbox(TextBox& box, int list, TTF_Font* font, int x, int y, int w, int h) {
    const int skip = std::max(1, TTF_FontLineSkip(font));
    const int visible = std::max(1, h / skip);
    const int total = static_cast<int>(box.lines.size());
    box.scroll = ui::scroll_clamp(box.scroll, total, visible);
    g_geom[list].visible = visible;
    g_geom[list].row_h = skip;
    for (int i = 0; i < visible && box.scroll + i < total; ++i) {
        const Line& line = box.lines[box.scroll + i];
        draw_text(font, x, y + i * skip, line.color, line.text);
    }
    if (total > visible) {
        // Scroll bar.
        const int bar_h = std::max(24, h * visible / total);
        const int bar_y = y + (h - bar_h) * box.scroll / std::max(1, total - visible);
        fill_rect(x + w - 6, y, 4, h, kWell);
        fill_rect(x + w - 6, bar_y, 4, bar_h, kCyan);
    }
}

bool textbox_overflows(const TextBox& box, int list) {
    return static_cast<int>(box.lines.size()) > g_geom[list].visible;
}

void scroll_box(TextBox& box, int list, ui::Action action) {
    const int visible = g_geom[list].visible;
    int delta = 0;
    if (action == ui::Action::ScrollUp) delta = -1;
    else if (action == ui::Action::ScrollDown) delta = 1;
    else if (action == ui::Action::PageUp) delta = -std::max(1, visible - 1);
    else if (action == ui::Action::PageDown) delta = std::max(1, visible - 1);
    box.scroll = ui::scroll_clamp(box.scroll + delta, static_cast<int>(box.lines.size()), visible);
}

// ------------------------------------------------------------- hint chips

struct Hint {
    uint64_t button;
    std::string key;
    std::string label;
};

std::string arrows_ud() { return "\xE2\x86\x91\xE2\x86\x93"; }  // ↑↓
std::string arrows_lr() { return "\xE2\x86\x90\xE2\x86\x92"; }  // ←→

// Bottom bar: one chip per button ("[A] abrir"). Each chip is also a touch
// target that acts as that button. Chips that do not fit are dropped.
void draw_hints(const std::vector<Hint>& hints) {
    fill_rect(0, kHeight - kHintBar, kWidth, kHintBar, kWell);
    fill_rect(0, kHeight - kHintBar, kWidth, 1, kDeck);
    int x = 20;
    const int y = kHeight - kHintBar + 10;
    for (const Hint& hint : hints) {
        const int key_w = std::max(32, text_width(g.fonts.small, hint.key) + 16);
        const int label_w = text_width(g.fonts.small, hint.label);
        const int total = key_w + 8 + label_w + 22;
        if (x + total - 22 > kWidth - 16) break;
        fill_rect(x, y, key_w, 32, kDeck);
        stroke_rect(x, y, key_w, 32, kCyan);
        draw_text(g.fonts.small, x + (key_w - text_width(g.fonts.small, hint.key)) / 2, y + 6,
                  kCyan, hint.key);
        draw_text(g.fonts.small, x + key_w + 8, y + 6, kSoft, hint.label);
        if (hint.button) add_hit(x - 4, y - 6, total - 10, 44, HitButton, LNone, 0, hint.button);
        x += total;
    }
}

// ------------------------------------------------------------------ status

void set_status(const std::string& text, Level level = Level::Info) {
    g.status = text;
    g.status_level = level;
    g.status_until = SDL_GetTicks() + (level == Level::Error ? 7000 : 4500);
}

SDL_Color level_color(Level level) {
    switch (level) {
    case Level::Ok: return kGood;
    case Level::Warn: return kWarn;
    case Level::Error: return kBad;
    default: return kInk;
    }
}

// Status strip just above the hint bar: the last message, or a quiet hint.
void draw_status_strip(const std::string& idle_text, SDL_Color idle_color) {
    const int y = kHeight - kHintBar - kStatusH;
    fill_rect(0, y, kWidth, kStatusH, kDeep);
    if (!g.status.empty() && SDL_GetTicks() < g.status_until) {
        const SDL_Color c = level_color(g.status_level);
        fill_rect(20, y + 6, 6, kStatusH - 12, c);
        draw_fit(g.fonts.small, 36, y + 5, kWidth - 60, c, g.status);
    } else if (!idle_text.empty()) {
        draw_fit(g.fonts.small, 36, y + 5, kWidth - 60, idle_color, idle_text);
    }
}

// ------------------------------------------------------------------ helpers

bool is_dir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool is_file(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string join(const std::string& base, const std::string& name) {
    if (base.empty()) return name;
    if (base.back() == '/') return base + name;
    return base + "/" + name;
}

std::string parent_of(const std::string& path) {
    std::string clean = path;
    while (clean.size() > 1 && clean.back() == '/') clean.pop_back();
    size_t slash = clean.find_last_of('/');
    if (slash == std::string::npos) return clean;
    std::string parent = clean.substr(0, slash);
    if (parent.empty()) return "/";
    if (parent.back() == ':') return parent + "/";
    return parent;
}

// Same structural check everywhere (browser, open, after a restore):
// G00/CMNDAT.BIN (or its .old) and S00 (backup.cpp).
bool valid_save_folder(const std::string& dir, std::string* why = nullptr) {
    std::string reason;
    const bool ok = save_folder_complete(dir, reason);
    if (!ok && why) *why = reason;
    return ok;
}

// A broken save (no CMNDAT, not even .old) can still be opened in recovery
// mode to restore a backup, as long as it looks like a save folder.
bool recoverable_save_folder(const std::string& dir) {
    return is_dir(join(dir, "G00")) || is_dir(join(dir, "S00"));
}

std::string normalized(std::string path) {
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    return path;
}

std::string default_dir() {
    if (is_dir("sdmc:/nx2-relink/pokopia/save")) return "sdmc:/nx2-relink/pokopia/save";
    if (is_dir("sdmc:/nx2-relink")) return "sdmc:/nx2-relink";
    return "sdmc:/";
}

void load_item_names() {
    // The tables have 6.000 lines: 3.0.0 uses 6.000 item ids (the obtained
    // table grows by 1.400 bytes) and its own archive names the ids that
    // PokoHex's 2.0.1 text left empty. Ids without a name (mostly unused or
    // not in this dump) stay unnamed and the picker shows them with Y.
    g.item_names.assign(6000, "");
    g_catalog_ok = false;
    // One table per language: romfs:/items/es.txt or romfs:/items/en.txt.
    const std::string path = "romfs:/items/" + std::string(i18n_code(i18n_lang())) + ".txt";
    FILE* file = std::fopen(path.c_str(), "rb");
    if (file) {
        int index = 0;
        char buffer[256];
        while (std::fgets(buffer, sizeof(buffer), file) && index < 6000) {
            size_t len = std::strlen(buffer);
            while (len > 0 && (buffer[len - 1] == '\n' || buffer[len - 1] == '\r'))
                buffer[--len] = 0;
            g.item_names[index++] = buffer;
        }
        std::fclose(file);
        g_catalog_ok = index > 0;
    }
    g.folded_names.resize(g.item_names.size());
    for (size_t i = 0; i < g.item_names.size(); ++i)
        g.folded_names[i] = ui::fold_search(g.item_names[i]);
    std::map<std::string, int> uses;
    for (const std::string& name : g.item_names)
        if (!name.empty()) ++uses[name];
    g.ambiguous_ids.assign(g.item_names.size(), false);
    for (size_t i = 0; i < g.item_names.size(); ++i)
        g.ambiguous_ids[i] = !g.item_names[i].empty() && uses[g.item_names[i]] > 1;
}

const std::string& item_name(uint16_t id) {
    static const std::string unknown = "?";
    if (id < g.item_names.size() && !g.item_names[id].empty()) return g.item_names[id];
    return unknown;
}

std::string item_label(uint16_t id) {
    if (id < g.item_names.size() && !g.item_names[id].empty()) return g.item_names[id];
    return trf("Objeto #{0}", {std::to_string(id)});
}


bool ask_text(const char* header, const std::string& initial, std::string& out, bool numeric,
              int max_len, bool allow_empty = false) {
    g.swallow_input = true;  // the A that closes the keyboard must not act again
    SwkbdConfig keyboard;
    const Result create_rc = swkbdCreate(&keyboard, 0);
    if (R_FAILED(create_rc)) {
        log_printf("swkbd create FAILED rc=0x%x", create_rc);
        char code[32];
        std::snprintf(code, sizeof(code), "0x%X", create_rc);
        set_status(trf("No se pudo abrir el teclado ({0})", {code}), Level::Error);
        return false;
    }
    swkbdConfigMakePresetDefault(&keyboard);
    if (numeric) swkbdConfigSetType(&keyboard, SwkbdType_NumPad);
    swkbdConfigSetHeaderText(&keyboard, header);
    swkbdConfigSetGuideText(&keyboard, header);
    swkbdConfigSetInitialText(&keyboard, initial.c_str());
    swkbdConfigSetStringLenMax(&keyboard, static_cast<u32>(max_len));
    char text[256] = {0};
    Result rc = swkbdShow(&keyboard, text, sizeof(text));
    swkbdClose(&keyboard);
    if (R_FAILED(rc)) {
        // Cancelling the keyboard ends the applet with this result; anything
        // else is a real failure and is reported instead of looking like B.
        if (rc != MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit)) {
            log_printf("swkbd show FAILED rc=0x%x", rc);
            char code[32];
            std::snprintf(code, sizeof(code), "0x%X", rc);
            set_status(trf("El teclado falló ({0})", {code}), Level::Error);
        }
        return false;
    }
    if (!allow_empty && text[0] == '\0') return false;
    out = text;
    return true;
}

void save_settings() {
    std::string error;
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/PokoEdit", 0777);
    if (!ui::settings_save(kSettingsPath, g.settings, error)) {
        log_printf("settings save FAILED: %s", error.c_str());
        set_status(trf("No se pudieron guardar los ajustes: {0}", {error}), Level::Warn);
    }
}

// ---------------------------------------------------------------- fonts / ui

bool init_ui(App& app) {
    if (R_FAILED(plInitialize(PlServiceType_User))) return false;
    app.fonts.pl_ready = true;
    if (R_FAILED(plGetSharedFontByType(&app.fonts.shared, PlSharedFontType_Standard)))
        return false;
    if (SDL_Init(SDL_INIT_VIDEO) < 0) return false;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "2");
    if (TTF_Init() < 0) return false;
    app.window = SDL_CreateWindow("PokoEdit", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  kWidth, kHeight, SDL_WINDOW_SHOWN);
    if (!app.window) return false;
    app.renderer =
        SDL_CreateRenderer(app.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app.renderer) app.renderer = SDL_CreateRenderer(app.window, -1, SDL_RENDERER_SOFTWARE);
    if (!app.renderer) return false;
    SDL_SetRenderDrawBlendMode(app.renderer, SDL_BLENDMODE_BLEND);

    auto open_font = [&](int size) -> TTF_Font* {
        SDL_RWops* rw = SDL_RWFromConstMem(app.fonts.shared.address, app.fonts.shared.size);
        if (!rw) return nullptr;
        return TTF_OpenFontRW(rw, 1, size);
    };
    app.fonts.small = open_font(17);
    app.fonts.body = open_font(21);
    app.fonts.title = open_font(34);
    if (app.fonts.body) {
        auto has = [&](Uint32 cp) { return TTF_GlyphIsProvided32(app.fonts.body, cp) != 0; };
        app.glyphs.arrows = has(0x2192) && has(0x2190) && has(0x2191) && has(0x2193);
        app.glyphs.times = has(0x00D7);
        app.glyphs.bullet = has(0x2022);
        app.glyphs.ellipsis = has(0x2026);
        app.glyphs.dash = has(0x2014);
        app.glyphs.quotes = has(0x00AB) && has(0x00BB);
        app.glyphs.minus = has(0x2212);
    }
    return app.fonts.body != nullptr && app.fonts.small != nullptr && app.fonts.title != nullptr;
}

void shutdown_ui(App& app) {
    if (app.fonts.small) TTF_CloseFont(app.fonts.small);
    if (app.fonts.body) TTF_CloseFont(app.fonts.body);
    if (app.fonts.title) TTF_CloseFont(app.fonts.title);
    if (app.renderer) SDL_DestroyRenderer(app.renderer);
    if (app.window) SDL_DestroyWindow(app.window);
    TTF_Quit();
    SDL_Quit();
    if (app.fonts.pl_ready) plExit();
}



void draw_chrome(const std::string& subtitle) {
    fill_rect(0, 0, kWidth, kHeight, kDeep);
    fill_rect(0, 0, kWidth, kTopBar, kDeck);
    fill_rect(0, kTopBar - 3, kWidth, 3, kCyan);
    draw_text(g.fonts.title, 28, 14, kCyan, "PokoEdit");
    draw_text(g.fonts.small, 200, 30, kSoft, subtitle);
    draw_right(g.fonts.small, kWidth - 24, 30, kDim, std::string("v") + kPokoEditVersion);
}

// Dims everything and starts an overlay: only its own touch targets count.
void begin_overlay() {
    fill_rect(0, 0, kWidth, kHeight, kShade);
    g_hits.clear();
}

void draw_panel(int x, int y, int w, int h, SDL_Color accent) {
    fill_rect(x, y, w, h, kDeck);
    stroke_rect(x, y, w, h, accent);
    stroke_rect(x + 1, y + 1, w - 2, h - 2, accent);
}

// Selected-row highlight used by every list.
void draw_row_bg(int x, int y, int w, int h, bool selected, SDL_Color base) {
    if (base.a) fill_rect(x, y, w, h, base);
    if (selected) {
        fill_rect(x, y, w, h, kDeck);
        stroke_rect(x, y, w, h, kCyan);
        fill_rect(x, y, 4, h, kCyan);
    }
}

void draw_list_scrollbar(int x, int y, int h, int count, int visible, int scroll) {
    if (count <= visible) return;
    const int bar_h = std::max(24, h * visible / count);
    const int bar_y = y + (h - bar_h) * scroll / std::max(1, count - visible);
    fill_rect(x, y, 4, h, kDeep);
    fill_rect(x, bar_y, 4, bar_h, kCyan);
}

// ---------------------------------------------------------------- busy panel

struct Busy {
    std::string title;
    std::string step;  // last restore step shown
    Uint32 last = 0;
    int files = 0;
} g_busy;

void draw_busy_frame(const std::string& detail) {
    draw_chrome(tr("trabajando…"));
    fill_rect(0, kHeight - kHintBar, kWidth, kHintBar, kWell);
    draw_panel(200, 250, 880, 200, kCyan);
    draw_text(g.fonts.title, 236, 276, kInk, g_busy.title);
    draw_fit(g.fonts.small, 236, 336, 810, kSoft, detail);
    draw_text(g.fonts.small, 236, 396, kWarn,
              tr("No apagues la consola ni saques la microSD hasta que termine."));
    SDL_RenderPresent(g.renderer);
    g_busy.last = SDL_GetTicks();
}

void busy_begin(const std::string& title, const std::string& detail) {
    g_busy.title = title;
    g_busy.step.clear();
    g_busy.files = 0;
    draw_busy_frame(detail);
}

// Redraws at most every 80 ms so progress never slows the work down.
void busy_progress(const std::string& detail) {
    if (SDL_GetTicks() - g_busy.last < 80) return;
    draw_busy_frame(detail);
}

std::string restore_step_text(const std::string& step) {
    if (step == "validated") return tr("Backup validado; copiando el CMNDAT.BIN actual a backups…");
    if (step == "backup") return tr("Copia previa hecha; escribiendo CMNDAT.BIN.tmp…");
    if (step == "staged") return tr("Temporal comprobado; apartando el CMNDAT.BIN actual…");
    if (step == "set_aside") return tr("Colocando el CMNDAT.BIN restaurado…");
    if (step == "promoted") return tr("Comprobado; limpiando la copia .old…");
    if (step == "extract") return tr("Extrayendo el ZIP a una carpeta temporal…");
    if (step == "extracted") return tr("Copia extraída y comprobada; revisando el save actual…");
    if (step == "rename_old") return tr("Renombrando el save actual a -old…");
    if (step == "rename_new") return tr("Poniendo la copia restaurada en su sitio…");
    if (step == "verify") return tr("Comprobando el save restaurado…");
    if (step == "done") return tr("Comprobación terminada…");
    return step;
}

// Shows progress of zip_create and of the restore steps while `work` runs.
template <typename Fn>
auto with_progress(const std::string& title, const std::string& detail, Fn work) {
    busy_begin(title, detail);
    zip_set_progress_hook([](const std::string& path) {
        ++g_busy.files;
        const size_t cut = path.find("/G00/") != std::string::npos   ? path.find("/G00/")
                           : path.find("/B00/") != std::string::npos ? path.find("/B00/")
                           : path.find("/S00/") != std::string::npos ? path.find("/S00/")
                                                                      : std::string::npos;
        const std::string rel = cut == std::string::npos ? path : path.substr(cut + 1);
        busy_progress(trf("Comprimiendo ({0}): {1}",
                          {std::to_string(g_busy.files), rel}));
    });
    restore_set_progress_hook([](const std::string& step) {
        // A new step is always shown; repeats of the same one (one "promote"
        // per file) go through the 80 ms limit.
        if (step != g_busy.step) {
            g_busy.step = step;
            draw_busy_frame(restore_step_text(step));
        } else {
            busy_progress(restore_step_text(step));
        }
    });
    auto result = work();
    zip_set_progress_hook(nullptr);
    restore_set_progress_hook(nullptr);
    g.swallow_input = true;
    return result;
}

// ------------------------------------------------------------------- modal

struct Modal {
    bool open = false;
    bool ok = false;  // green "Hecho" title instead of the red "Aviso"
} g_modal;

void show_modal(const std::string& text, bool ok) {
    g_modal.open = true;
    g_modal.ok = ok;
    g_modal_box.lines = wrap_lines({Line{text, kInk}}, g.fonts.small, 940);
    g_modal_box.scroll = 0;
}

void draw_modal() {
    begin_overlay();
    const SDL_Color accent = g_modal.ok ? kGood : kBad;
    draw_panel(140, 110, 1000, 470, accent);
    draw_text(g.fonts.title, 176, 128, accent, g_modal.ok ? tr("Hecho") : tr("Aviso"));
    draw_textbox(g_modal_box, LModal, g.fonts.small, 176, 186, 950, 370);
    std::vector<Hint> hints{{kA, "A", tr("cerrar")}};
    if (textbox_overflows(g_modal_box, LModal)) hints.push_back({0, arrows_ud(), tr("desplazar")});
    draw_hints(hints);
}

void modal_input(uint64_t down) {
    const ui::Action action = ui::dialog_action(ui::DialogKind::Modal, down);
    if (action == ui::Action::Accept) g_modal.open = false;
    else scroll_box(g_modal_box, LModal, action);
}

// ------------------------------------------------------------------- menu

// MenuFeature: a menu opened by the active feature tab; its choice goes to
// that tab's *_menu_choice(). MenuPaint: the paint editor of an inventory slot.
enum MenuContext { MenuShortcuts = 1, MenuSettings, MenuSlot, MenuFilter, MenuFeature, MenuPaint };
ui::Menu g_menu;
std::vector<std::string> g_shortcut_paths;

void draw_menu() {
    begin_overlay();
    const int count = static_cast<int>(g_menu.items.size());
    const int row_h = 48;
    const int h = std::min(500, 110 + count * row_h);
    const int x = 260, w = 760, y = (kHeight - kHintBar - h) / 2;
    draw_panel(x, y, w, h, kCyan);
    draw_fit(g.fonts.body, x + 28, y + 20, w - 56, kInk, g_menu.title);
    const int list_top = y + 66;
    const int visible = std::max(1, (h - 86) / row_h);
    ui::nav_fit(g_menu.nav, count, visible);
    g_geom[LMenu] = Geom{visible, row_h};
    for (int row = 0; row < visible; ++row) {
        const int index = g_menu.nav.scroll + row;
        if (index >= count) break;
        const ui::MenuItem& item = g_menu.items[index];
        const int ry = list_top + row * row_h;
        const bool selected = index == g_menu.nav.selected;
        draw_row_bg(x + 20, ry, w - 40, row_h - 4, selected, SDL_Color{0, 0, 0, 0});
        const SDL_Color c = !item.enabled ? kOff : selected ? kInk : kSoft;
        const int detail_w = item.detail.empty() ? 0 : std::min(300, text_width(g.fonts.small, item.detail));
        draw_fit(g.fonts.body, x + 40, ry + 9, w - 100 - detail_w, c, item.label);
        if (!item.detail.empty())
            draw_fit(g.fonts.small, x + w - 40 - detail_w, ry + 13, detail_w,
                     item.enabled ? kDim : kOff, item.detail);
        add_hit(x + 20, ry, w - 40, row_h - 4, HitRow, LMenu, index, 0);
    }
    draw_list_scrollbar(x + w - 14, list_top, visible * row_h, count, visible, g_menu.nav.scroll);
    draw_hints({{kA, "A", tr("elegir")}, {kB, "B", tr("cerrar")}, {0, arrows_ud(), tr("mover")}});
}

// ------------------------------------------------------------------- browser

struct Browser {
    std::string dir;
    std::vector<std::string> names;
    std::vector<std::string> paths;
    std::vector<bool> valid_save;
    std::vector<bool> has_primary;
    std::vector<bool> recoverable;
    std::vector<std::string> why;  // why a row is not a complete save
    // The open folder itself, checked once per refresh (not while drawing).
    bool dir_valid = false;
    bool dir_recoverable = false;
    std::string dir_why;
    ui::ListNav nav;
    std::string error;
};

Browser g_browser;

void refresh_browser(Browser& browser) {
    browser.names.clear();
    browser.paths.clear();
    browser.valid_save.clear();
    browser.has_primary.clear();
    browser.recoverable.clear();
    browser.error.clear();
    if (browser.dir != "sdmc:/") {
        browser.names.push_back("..");
        browser.paths.push_back(parent_of(browser.dir));
    }
    DIR* handle = opendir(browser.dir.c_str());
    if (!handle) {
        browser.error = TR_NOOP("No se puede abrir la carpeta");
    } else {
        std::vector<std::string> dirs;
        while (dirent* entry = readdir(handle)) {
            if (entry->d_name[0] == '.') continue;
            std::string path = join(browser.dir, entry->d_name);
            if (is_dir(path)) dirs.push_back(entry->d_name);
        }
        closedir(handle);
        std::sort(dirs.begin(), dirs.end(), [](const std::string& a, const std::string& b) {
            return ui::fold_search(a) < ui::fold_search(b);
        });
        for (const std::string& name : dirs) {
            browser.names.push_back(name);
            browser.paths.push_back(join(browser.dir, name));
        }
    }
    browser.valid_save.assign(browser.names.size(), false);
    browser.has_primary.assign(browser.names.size(), false);
    browser.recoverable.assign(browser.names.size(), false);
    browser.why.assign(browser.names.size(), std::string());
    for (size_t i = 0; i < browser.names.size(); ++i) {
        if (browser.names[i] == "..") continue;
        std::string why;
        browser.valid_save[i] = valid_save_folder(browser.paths[i], &why);
        browser.why[i] = why;
        browser.has_primary[i] = is_file(join(browser.paths[i], "G00/CMNDAT.BIN"));
        browser.recoverable[i] = recoverable_save_folder(browser.paths[i]);
    }
    browser.dir_why.clear();
    browser.dir_valid = valid_save_folder(browser.dir, &browser.dir_why);
    browser.dir_recoverable = recoverable_save_folder(browser.dir);
    browser.nav.selected = ui::clamp_index(browser.nav.selected,
                                           static_cast<int>(browser.names.size()));
    if (browser.names.empty()) browser.nav = ui::ListNav{};
}

void browser_go(const std::string& dir, const std::string& select_path = "") {
    g_browser.dir = dir;
    g_browser.nav = ui::ListNav{};
    refresh_browser(g_browser);
    if (!select_path.empty()) {
        for (size_t i = 0; i < g_browser.paths.size(); ++i)
            if (normalized(g_browser.paths[i]) == normalized(select_path) &&
                g_browser.names[i] != "..")
                g_browser.nav.selected = static_cast<int>(i);
    }
}

void browser_up() {
    if (g_browser.dir == "sdmc:/") return;
    const std::string child = g_browser.dir;
    browser_go(parent_of(g_browser.dir), child);
}

bool browser_row_is_save(int index) {
    if (index < 0 || index >= static_cast<int>(g_browser.names.size())) return false;
    if (g_browser.names[index] == "..") return false;
    return g_browser.valid_save[index] || g_browser.recoverable[index];
}

void draw_browser() {
    Browser& b = g_browser;
    draw_chrome(tr("editor de saves de Pokémon Pokopia"));
    draw_text(g.fonts.small, 28, kTopBar + 12, kSoft,
              tr("Elige la carpeta del save (la que contiene G00 y S00)"));
    fill_rect(24, kTopBar + 38, kWidth - 48, 40, kWell);
    draw_fit(g.fonts.body, 36, kTopBar + 45, kWidth - 72, kInk, b.dir);

    const int list_top = kContentTop + 4;
    const int list_height = kContentBottom - list_top;
    const int visible = std::max(1, list_height / kRowHeight);
    const int count = static_cast<int>(b.names.size());
    ui::nav_fit(b.nav, count, visible);
    g_geom[LBrowser] = Geom{visible, kRowHeight};

    fill_rect(24, list_top, kWidth - 48, list_height, kWell);
    for (int row = 0; row < visible; ++row) {
        const int index = b.nav.scroll + row;
        if (index >= count) break;
        const int y = list_top + row * kRowHeight;
        const bool selected = index == b.nav.selected;
        draw_row_bg(28, y + 2, kWidth - 56, kRowHeight - 4, selected, SDL_Color{0, 0, 0, 0});
        const bool is_parent = b.names[index] == "..";
        const bool has_save = !is_parent && b.valid_save[index];
        const bool has_primary = b.has_primary[index];
        const std::string label = is_parent ? tr("..  (subir)") : b.names[index];
        draw_fit(g.fonts.body, 44, y + 10, kWidth - 360, selected ? kInk : kSoft, label);
        if (has_save)
            draw_right(g.fonts.small, kWidth - 50, y + 15, has_primary ? kGood : kWarn,
                       has_primary ? tr("save de Pokopia") : tr("recuperable (.old)"));
        else if (!is_parent && b.recoverable[index])
            draw_right(g.fonts.small, kWidth - 50, y + 15, kBad,
                       b.why[index] == tr("falta la carpeta S00") ? tr("sin S00 (recuperar)")
                                                              : tr("sin CMNDAT (recuperar)"));
        add_hit(28, y + 2, kWidth - 56, kRowHeight - 4, HitRow, LBrowser, index, 0);
    }
    draw_list_scrollbar(kWidth - 32, list_top, list_height, count, visible, b.nav.scroll);
    if (!b.error.empty())
        draw_text(g.fonts.body, 44, list_top + 60, kBad, tr(b.error));
    else if (count <= (b.dir == "sdmc:/" ? 0 : 1))
        draw_text(g.fonts.body, 44, list_top + (count ? kRowHeight + 12 : 12), kDim,
                  tr("Sin subcarpetas."));

    std::string idle = tr("Y: atajos (nx2-relink, /switch, JKSV…)   −: ajustes");
    if (b.dir_valid) idle = tr("Esta carpeta es un save: pulsa X para abrirla.");
    draw_status_strip(idle, kDim);

    std::vector<Hint> hints;
    hints.push_back({kA, "A", browser_row_is_save(b.nav.selected) ? tr("abrir save") : tr("entrar")});
    if (b.dir_valid || b.dir_recoverable)
        hints.push_back({kX, "X", tr("abrir esta carpeta")});
    hints.push_back({kB, "B", tr("subir")});
    hints.push_back({kY, "Y", tr("atajos")});
    hints.push_back({0, "L/R", tr("página")});
    hints.push_back({kMinus, "−", tr("ajustes")});
    hints.push_back({kPlus, "+", tr("salir")});
    draw_hints(hints);
}

void open_shortcuts_menu() {
    struct Candidate {
        const char* label;
        std::string path;
    };
    std::vector<Candidate> candidates;
    if (!g.settings.last_dir.empty())
        candidates.push_back({tr("Último save abierto"), g.settings.last_dir});
    candidates.push_back({tr("Save del port (nx2-relink)"), "sdmc:/nx2-relink/pokopia/save"});
    candidates.push_back({"nx2-relink", "sdmc:/nx2-relink"});
    candidates.push_back({"JKSV", "sdmc:/JKSV"});
    candidates.push_back({"switch", "sdmc:/switch"});
    candidates.push_back({tr("Raíz de la microSD"), "sdmc:/"});
    std::vector<ui::MenuItem> items;
    g_shortcut_paths.clear();
    for (const Candidate& c : candidates) {
        const bool exists = is_dir(c.path);
        items.push_back(ui::MenuItem{c.label, exists ? c.path : tr("no existe"),
                                     static_cast<int>(g_shortcut_paths.size()), exists});
        g_shortcut_paths.push_back(c.path);
    }
    ui::menu_open(g_menu, MenuShortcuts, tr("Ir a…"), items);
}

std::vector<ui::MenuItem> settings_items() {
    const bool touch_failed = g_touch_init.tried && !g_touch_init.ok;
    return {
        {tr("Confirmar antes de guardar"),
         g.settings.confirm_save ? tr("Sí (recomendado)") : tr("No"), 1, true},
        {tr("Pantalla táctil"),
         touch_failed ? tr("no disponible") : g.settings.touch ? tr("Sí") : tr("No"), 2,
         !touch_failed},
        {tr("Olvidar la última carpeta"), g.settings.last_dir.empty() ? tr("vacío") : "", 3,
         !g.settings.last_dir.empty()},
        {tr("Idioma / Language"), g.settings.lang == "en" ? "English" : "Español", 4, true},
    };
}

void open_settings_menu() {
    ui::menu_open(g_menu, MenuSettings,
                  tr("Ajustes (sdmc:/switch/PokoEdit/settings.ini)"), settings_items());
}

// -------------------------------------------------------------------- editor

struct ManifestCache {
    uint64_t size = 0;
    time_t mtime = 0;
    bool loaded = false;
    bool unreadable = false;   // the ZIP itself (central directory) is unreadable
    bool no_manifest = false;  // readable ZIP without a PokoEdit manifest
    std::string error;
    ui::ManifestSummary summary;
};

struct Editor {
    SaveFile save;
    std::string folder;
    bool active = false;
    int tab = 0;  // 0 = monedas, 1 = inventario, 2 = jugador, 3 = backups
    std::string backup_path;

    // Inventory view.
    ui::ListNav inv_nav;
    std::string inv_query;
    ui::SlotFilter inv_filter = ui::SlotFilter::All;
    std::vector<int> inv_view;

    // What was loaded (for the diff and "undo this slot").
    ui::Snapshot base;
    std::vector<ItemSlot> base_items;
    // Cached inventory view inputs (filter_slots runs only when they change).
    std::vector<ui::SlotView> inv_slots;
    std::string inv_view_query;
    ui::SlotFilter inv_view_filter = ui::SlotFilter::All;
    bool inv_view_ok = false;

    bool discard_prompt = false;
    bool save_confirm = false;

    // Backups tab.
    std::vector<BackupInfo> backups;
    std::string backups_error;
    uint64_t backups_total = 0;
    uint64_t free_bytes = 0;
    bool free_known = false;
    ui::ListNav b_nav;
    bool restore_confirm = false;
    RestorePlan plan;  // shown in the confirmation, re-checked on execution
    std::map<std::string, ManifestCache> manifests;

    // Recovery mode: the save could not be loaded (or a 0.4/0.5 restore is
    // pending). Only the Backups tab works; editing and saving are blocked.
    bool recovery = false;
    std::string recovery_reason;
    // A 0.4/0.5 restore journal names this folder (or cannot be read): the
    // folder is locked (no edit, save, backup or restore) until it is
    // resolved with that version or from the PC. 0.6 never touches it.
    bool legacy_locked = false;
    LegacyJournal legacy;
};

Editor g_editor;
// Tab ids. 0..3 keep their historic numbers (the code compares them
// directly); the PokoHex feature tabs (tab_*.inc) come after. kTabOrder is
// the order shown in the tab bar and walked by ZL/ZR.
enum TabId {
    kTabCoins = 0, kTabInventory = 1, kTabPlayer = 2, kTabBackups = 3,
    kTabVillagers = 4, kTabAbilities = 5, kTabCatalogue = 6, kTabPhotos = 7, kTabFlags = 8,
};
constexpr int kTabCount = 9;
constexpr int kTabOrder[kTabCount] = {kTabCoins,     kTabInventory, kTabPlayer,
                                      kTabVillagers, kTabAbilities, kTabCatalogue,
                                      kTabPhotos,    kTabFlags,     kTabBackups};

// Game tables (romfs:/data) for the feature tabs; false hides those tabs.
bool g_gamedata_ok = false;
// The English table loaded at startup; without it English is not offered.
bool g_i18n_ok = false;
std::string g_gamedata_error;

// G00/SCSHDAT.BIN, loaded on demand by the Fotos tab (48/82.7 MB in memory).
// Reset whenever CMNDAT is (re)loaded; saved before CMNDAT by handle_save().
struct Shots {
    ScreenshotSave file;
    bool tried = false;  // a load was attempted for this save
    std::string error;   // load error (tried && !file.loaded())
    // SCSHDAT.BIN was written in this session: the deleted photos cannot be
    // brought back by undo any more (only from its backup).
    bool committed = false;
};
Shots g_shots;

// The feature tabs need the game tables and a 2.0.1 or 3.0.0 save.
bool feature_tabs_usable() {
    return g_gamedata_ok && g_editor.save.loaded() && g_editor.save.layout() &&
           features_available(g_editor.save.layout()->version);
}
uint32_t save_version() {
    return g_editor.save.layout() ? g_editor.save.layout()->version : 0;
}

struct Picker {
    bool active = false;
    int slot = 0;
    std::vector<uint16_t> ids;
    ui::ListNav nav;
    std::string query;
    bool named_only = true;
    uint16_t warn_id = 0;  // armed "unnamed id" warning (A again adds it)
} g_picker;

ui::Diff g_diff;  // diff of this frame, computed once before drawing

ui::Snapshot snapshot_of(const SaveFile& save) {
    ui::Snapshot snap;
    snap.loaded = save.loaded();
    if (!snap.loaded) return snap;
    snap.coins_editable = save.life_coins_editable();
    snap.coins = snap.coins_editable ? save.life_coins() : 0;
    snap.name_valid = save.name_valid();
    snap.name = save.player_name();
    snap.slots.resize(SaveFile::kInventoryCount);
    for (int i = 0; i < SaveFile::kInventoryCount; ++i) {
        const ItemSlot& item = save.item(i);
        snap.slots[i] = ui::SlotView{item.item_id(), item.count()};
    }
    return snap;
}

void take_base() {
    g_editor.base = snapshot_of(g_editor.save);
    g_editor.base_items.clear();
    if (g_editor.save.loaded())
        for (int i = 0; i < SaveFile::kInventoryCount; ++i)
            g_editor.base_items.push_back(g_editor.save.item(i));
    g_editor.inv_view_ok = false;
}

bool slot_changed(int slot) {
    if (slot < 0 || slot >= static_cast<int>(g_editor.base_items.size())) return false;
    return std::memcmp(g_editor.base_items[slot].bytes, g_editor.save.item(slot).bytes, 5) != 0;
}

// Paint of an item as PokoHex describes it (ItemPaintInfo.GetDescription):
// "Rojo / Azul", "Estampado 7 / Negro"; "sin pintura" when default. Empty
// when the item cannot be painted or the game tables are missing.
std::string paint_description(uint32_t raw) {
    const uint16_t id = static_cast<uint16_t>(raw & 0x1FFF);
    const int count = g_gamedata_ok && id != 0 ? paint_color_count(id) : 0;
    if (count == 0) return "";
    const features::ItemPaint paint = features::decode_paint(raw);
    if (paint.pattern == 0 && paint.color1 == 0 && (count < 2 || paint.color2 == 0) &&
        (count < 3 || paint.color3 == 0))
        return tr("sin pintura");
    std::string text = paint.pattern ? trf("Estampado {0}", {std::to_string(paint.pattern)})
                                     : paint_color_name(paint.color1);
    if (count > 1) text += " / " + paint_color_name(paint.color2);
    if (count > 2) text += " / " + paint_color_name(paint.color3);
    return text;
}

// The id/count diff plus slots whose raw bytes changed with the same id and
// count (e.g. paint bits lost by switching to another item and back), so the
// confirmation never hides a write. Reconciled with SaveFile::has_changes():
// the badge, B, the confirmation and save() share that one comparison.
ui::Diff current_diff() {
    ui::Diff diff = ui::compute_diff(
        g_editor.base, snapshot_of(g_editor.save), [](uint16_t id) { return item_name(id); },
        g_editor.save.newly_collected(),
        [](uint16_t id) { return id < g.ambiguous_ids.size() && g.ambiguous_ids[id]; });
    const bool photos_changed = g_shots.file.loaded() && g_shots.file.is_edited();
    const bool bytes_changed = g_editor.save.has_changes() || photos_changed;
    // PokoHex features (villagers, abilities, catalogue, photos, flags).
    if (g_editor.save.loaded() && g_gamedata_ok) {
        for (const std::string& text :
             feature_diff_lines(g_editor.save.original_payload(), g_editor.save.payload(),
                                save_version(), g.item_names)) {
            diff.lines.push_back({text, true});
            ++diff.changes;
        }
    }
    if (photos_changed) {
        diff.lines.push_back({trf("SCSHDAT.BIN: se borran {0} foto(s) de retos reiniciados",
                                  {std::to_string(g_shots.file.changed_count())}),
                              true});
        ++diff.changes;
    }
    if (!g_editor.save.loaded() || g_editor.base.slots.size() != g_editor.base_items.size()) {
        ui::reconcile_diff(diff, bytes_changed);
        return diff;
    }
    std::vector<ui::DiffLine> extra;
    for (int i = 0; i < static_cast<int>(g_editor.base_items.size()); ++i) {
        if (!slot_changed(i)) continue;
        const ItemSlot& now = g_editor.save.item(i);
        const ui::SlotView& was = g_editor.base.slots[i];
        if (was.id != now.item_id()) continue;  // compute_diff shows the new item
        const bool count_changed = !now.empty() && was.count != now.count();
        const std::string where = std::string(ui::slot_label(i));
        const std::string paint_was = paint_description(g_editor.base_items[i].raw());
        const std::string paint_now = paint_description(now.raw());
        // The paint is compared on its own: a quantity change in the same slot
        // must not hide it.
        if (now.empty())
            extra.push_back({trf("{0} {1}: se limpian bytes residuales de la ranura vacía",
                                 {i < kMainSlots ? tr("Ranura") : tr("Barra"), where}),
                             true});
        else if (!paint_now.empty() && paint_was != paint_now)
            extra.push_back({trf("{0} {1}: pintura de {2}: {3} → {4}",
                                 {i < kMainSlots ? tr("Ranura") : tr("Barra"), where,
                                  item_label(now.item_id()), paint_was, paint_now}),
                             true});
        else if (!count_changed)
            extra.push_back({trf("{0} {1}: cambian los datos internos (pintura/color) de {2}",
                                 {i < kMainSlots ? tr("Ranura") : tr("Barra"), where,
                                  item_label(now.item_id())}),
                             true});
    }
    if (!extra.empty()) {
        auto& lines = diff.lines;
        lines.erase(std::remove_if(lines.begin(), lines.end(),
                                   [](const ui::DiffLine& l) {
                                       // the same key compute_diff uses (also in English)
                                       return l.text == tr("Inventario: sin cambios");
                                   }),
                    lines.end());
        // The name line of compute_diff, in the current language ("Nombre: " /
        // "Name: "): the text of its "changed" form up to the first «.
        const std::string name_line = trf("Nombre: «{0}» → «{1}»", {std::string(), std::string()});
        const std::string name_prefix = name_line.substr(0, name_line.find("«"));
        auto at = std::find_if(lines.begin(), lines.end(), [&](const ui::DiffLine& l) {
            return l.text == tr("Nombre: sin cambios") ||
                   l.text.compare(0, name_prefix.size(), name_prefix) == 0;
        });
        lines.insert(at, extra.begin(), extra.end());
        diff.inventory = true;
        diff.changes += static_cast<int>(extra.size());
    }
    ui::reconcile_diff(diff, bytes_changed);
    return diff;
}

void refresh_backups() {
    std::string error;
    g_editor.backups_error.clear();
    if (!list_backups(kBackupDir, g_editor.backups, error)) {
        g_editor.backups_error = error;
        log_printf("list backups FAILED: %s", error.c_str());
    }
    g_editor.backups_total = 0;
    for (const BackupInfo& info : g_editor.backups) g_editor.backups_total += info.size;
    g_editor.free_known = disk_free_bytes("sdmc:/", g_editor.free_bytes);
    g_editor.b_nav.selected =
        ui::clamp_index(g_editor.b_nav.selected, static_cast<int>(g_editor.backups.size()));
}

// Reads the manifest of a full ZIP (central directory + one small entry; no
// verification) once per file, for the list and the detail panel.
const ManifestCache& manifest_for(const BackupInfo& info) {
    ManifestCache& cache = g_editor.manifests[info.path];
    if (cache.loaded && cache.size == info.size && cache.mtime == info.mtime) return cache;
    cache = ManifestCache{};
    cache.loaded = true;
    cache.size = info.size;
    cache.mtime = info.mtime;
    if (!info.full || info.broken) return cache;
    std::vector<ZipEntryInfo> entries;
    std::string error;
    if (!zip_list(info.path, entries, error)) {
        cache.unreadable = true;
        cache.error = error;
        return cache;
    }
    bool has_manifest = false;
    for (const ZipEntryInfo& entry : entries)
        if (entry.name == kBackupManifest) has_manifest = true;
    if (!has_manifest) {
        cache.no_manifest = true;
        cache.error = "sin manifiesto de PokoEdit";
        return cache;
    }
    std::vector<uint8_t> bytes;
    if (!zip_read_entry(info.path, kBackupManifest, bytes, error, 1024 * 1024)) {
        cache.error = trf("manifiesto ilegible: {0}", {error});
        return cache;
    }
    cache.summary = ui::summarize_manifest(std::string(bytes.begin(), bytes.end()));
    if (!cache.summary.ok) cache.error = tr("manifiesto desconocido");
    return cache;
}

std::string backup_state_text(const BackupInfo& info, SDL_Color& color) {
    if (info.broken) {
        color = kBad;
        return tr("roto");
    }
    if (!info.full) {
        color = kDim;
        return tr("solo CMNDAT");
    }
    const ManifestCache& m = manifest_for(info);
    if (m.unreadable) {
        color = kBad;
        return tr("ZIP ilegible");
    }
    if (m.no_manifest) {
        color = kWarn;
        return tr("sin inventario");
    }
    if (!m.error.empty() || !m.summary.ok) {
        color = kBad;
        return tr("manifiesto ilegible");
    }
    color = m.summary.complete ? kGood : kWarn;
    return m.summary.complete ? tr("completo") : tr("parcial");
}

// Rebuilds the filtered inventory view only when the slots, the query or the
// filter changed (it runs every frame).
void update_inv_view() {
    std::vector<ui::SlotView> slots;
    if (g_editor.save.loaded()) {
        slots.resize(SaveFile::kInventoryCount);
        for (int i = 0; i < SaveFile::kInventoryCount; ++i) {
            const ItemSlot& item = g_editor.save.item(i);
            slots[i] = ui::SlotView{item.item_id(), item.count()};
        }
    }
    const bool same_slots =
        slots.size() == g_editor.inv_slots.size() &&
        std::equal(slots.begin(), slots.end(), g_editor.inv_slots.begin(),
                   [](const ui::SlotView& a, const ui::SlotView& b) {
                       return a.id == b.id && a.count == b.count;
                   });
    if (g_editor.inv_view_ok && same_slots && g_editor.inv_view_query == g_editor.inv_query &&
        g_editor.inv_view_filter == g_editor.inv_filter)
        return;
    g_editor.inv_view = ui::filter_slots(slots, g.folded_names, g_editor.inv_query,
                                         g_editor.inv_filter);
    g_editor.inv_slots = std::move(slots);
    g_editor.inv_view_query = g_editor.inv_query;
    g_editor.inv_view_filter = g_editor.inv_filter;
    g_editor.inv_view_ok = true;
}

bool inv_filter_active() {
    return !g_editor.inv_query.empty() || g_editor.inv_filter != ui::SlotFilter::All;
}

// Applies a new filter, keeping the selected slot when it is still listed.
void set_inv_filter(const std::string& query, ui::SlotFilter filter) {
    const int old_slot = g_editor.inv_view.empty()
                             ? -1
                             : g_editor.inv_view[ui::clamp_index(
                                   g_editor.inv_nav.selected,
                                   static_cast<int>(g_editor.inv_view.size()))];
    g_editor.inv_query = query;
    g_editor.inv_filter = filter;
    update_inv_view();
    g_editor.inv_nav = ui::ListNav{};
    for (size_t i = 0; i < g_editor.inv_view.size(); ++i)
        if (g_editor.inv_view[i] == old_slot) g_editor.inv_nav.selected = static_cast<int>(i);
}

int inv_selected_slot() {
    if (g_editor.inv_view.empty()) return -1;
    return g_editor.inv_view[ui::clamp_index(g_editor.inv_nav.selected,
                                             static_cast<int>(g_editor.inv_view.size()))];
}

std::vector<bool> tab_availability() {
    std::vector<bool> available(kTabCount, false);
    if (g_editor.recovery) {
        available[3] = true;
        return available;
    }
    available[0] = g_editor.save.life_coins_editable();
    available[1] = available[2] = available[3] = true;
    const bool features = feature_tabs_usable();
    for (int tab = kTabVillagers; tab <= kTabFlags; ++tab) available[tab] = features;
    return available;
}

void tab_entered(int tab);  // feature tabs (tab_*.inc), defined after them

void select_tab(int tab) {
    if (tab < 0 || tab >= kTabCount) return;
    if (!tab_availability()[tab]) {
        if (g_editor.recovery)
            set_status(tr("Modo recuperación: solo la pestaña Backups"), Level::Warn);
        else if (tab == kTabCoins)
            set_status(tr("Este save no tiene monedas editables"), Level::Warn);
        else if (!g_gamedata_ok)
            set_status(trf("Faltan los datos del juego: {0}", {g_gamedata_error}), Level::Warn);
        else set_status(tr("Solo disponible en saves 2.0.1 y 3.0.0"), Level::Warn);
        return;
    }
    g_editor.tab = tab;
    if (tab == 3) refresh_backups();
    tab_entered(tab);
}

void switch_tab(int direction) {
    if (g_editor.recovery) {
        set_status(tr("Modo recuperación: solo la pestaña Backups"), Level::Warn);
        return;
    }
    // cycle_tab walks positions; map them through the display order.
    const std::vector<bool> by_id = tab_availability();
    std::vector<bool> by_pos(kTabCount);
    int pos = 0;
    for (int i = 0; i < kTabCount; ++i) {
        by_pos[i] = by_id[kTabOrder[i]];
        if (kTabOrder[i] == g_editor.tab) pos = i;
    }
    select_tab(kTabOrder[ui::cycle_tab(pos, direction, by_pos)]);
}

// ---------------------------------------------------------------- picker

void rebuild_picker() {
    g_picker.ids = ui::filter_items(g.folded_names, g_picker.query, g_picker.named_only);
    // The name table is 6.000 entries long for every language, but 1.0.4 and
    // 2.0.1 only accept the first 4.600 item ids. Do not offer (or write) the
    // 3.0.0-only ids on an older save.
    const int limit = g_editor.save.loaded() ? g_editor.save.item_limit() : 4600;
    g_picker.ids.erase(std::remove_if(g_picker.ids.begin(), g_picker.ids.end(),
                                      [limit](uint16_t id) { return id >= limit; }),
                       g_picker.ids.end());
    g_picker.nav.selected =
        ui::clamp_index(g_picker.nav.selected, static_cast<int>(g_picker.ids.size()));
}

void open_picker(int slot) {
    g_picker.active = true;
    g_picker.slot = slot;
    g_picker.nav = ui::ListNav{};
    g_picker.query.clear();
    g_picker.named_only = g_catalog_ok;
    g_picker.warn_id = 0;
    rebuild_picker();
    // Start on the slot's current item.
    const uint16_t current = g_editor.save.item(slot).item_id();
    for (size_t i = 0; current && i < g_picker.ids.size(); ++i)
        if (g_picker.ids[i] == current) g_picker.nav.selected = static_cast<int>(i);
}

void draw_picker() {
    begin_overlay();
    const int x = 110, y = 54, w = 1060, h = kHeight - kHintBar - 54 - 18;
    draw_panel(x, y, w, h, kCyan);
    draw_text(g.fonts.title, x + 28, y + 14, kInk, tr("Elegir objeto"));
    const ItemSlot& current = g_editor.save.item(g_picker.slot);
    const std::string now = current.empty()
                                ? tr("vacía")
                                : item_label(current.item_id()) + " ×" +
                                      std::to_string(current.count());
    const std::string count_text = i18n_number(static_cast<int64_t>(g_picker.ids.size()));
    const std::string suffix = g_picker.named_only ? "" : tr(" (incluye sin nombre)");
    const std::string sub =
        g_picker.slot < kMainSlots
            ? trf("Ranura {0}  ·  ahora: {1}  ·  {2} objetos{3}",
                  {ui::slot_label(g_picker.slot), now, count_text, suffix})
            : trf("Barra secundaria {0}  ·  ahora: {1}  ·  {2} objetos{3}",
                  {ui::slot_label(g_picker.slot), now, count_text, suffix});
    draw_fit(g.fonts.small, x + 28, y + 60, w - 56, kSoft, sub);

    fill_rect(x + 20, y + 88, w - 40, 38, kWell);
    stroke_rect(x + 20, y + 88, w - 40, 38, g_picker.query.empty() ? kDeck : kCyan);
    draw_fit(g.fonts.body, x + 32, y + 95, w - 64, g_picker.query.empty() ? kDim : kInk,
             g_picker.query.empty()
                 ? std::string(tr("Toca aquí o pulsa X para buscar por nombre o ID (#123 = ID exacto)"))
                 : trf("Buscar: {0}", {g_picker.query}));
    add_hit(x + 20, y + 88, w - 40, 38, HitButton, LNone, 0, kX);

    const int count = static_cast<int>(g_picker.ids.size());
    // The "unnamed id" warning belongs to the selected row: any other
    // selection (pad, ZL/ZR, L/R, touch) disarms it.
    if (g_picker.warn_id &&
        (count == 0 || g_picker.ids[ui::clamp_index(g_picker.nav.selected, count)] != g_picker.warn_id))
        g_picker.warn_id = 0;
    const int warn_h = g_picker.warn_id ? 36 : 0;
    const int list_top = y + 136;
    const int row_h = 42;
    const int visible = std::max(1, (y + h - 12 - warn_h - list_top) / row_h);
    ui::nav_fit(g_picker.nav, count, visible);
    g_geom[LPicker] = Geom{visible, row_h};

    for (int row = 0; row < visible; ++row) {
        const int index = g_picker.nav.scroll + row;
        if (index >= count) break;
        const uint16_t id = g_picker.ids[index];
        const int ry = list_top + row * row_h;
        const bool selected = index == g_picker.nav.selected;
        draw_row_bg(x + 24, ry + 1, w - 48, row_h - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_right(g.fonts.small, x + 92, ry + 11, kDim, std::to_string(id));
        const std::string& name = g.item_names[id];
        draw_fit(g.fonts.body, x + 110, ry + 7, w - 420, selected ? kInk : kSoft,
                 name.empty() ? trf("Objeto #{0}", {std::to_string(id)}) : name);
        if (id == current.item_id() && !current.empty())
            draw_right(g.fonts.small, x + w - 40, ry + 11, kCyan, tr("en la ranura"));
        else if (g_editor.save.item_collected(id))
            draw_right(g.fonts.small, x + w - 40, ry + 11, kDim, tr("en tu colección"));
        add_hit(x + 24, ry + 1, w - 48, row_h - 2, HitRow, LPicker, index, 0);
    }
    draw_list_scrollbar(x + w - 16, list_top, visible * row_h, count, visible,
                        g_picker.nav.scroll);
    if (g_picker.ids.empty())
        draw_text(g.fonts.body, x + 40, list_top + 20, kWarn,
                  g_picker.query.empty() ? std::string(tr("No hay objetos."))
                                         : trf("Sin resultados para «{0}».", {g_picker.query}));
    if (g_picker.warn_id) {
        // Inside the panel: the status strip is hidden behind the overlay.
        fill_rect(x + 20, y + h - 12 - warn_h, w - 40, warn_h - 4, kWell);
        draw_fit(g.fonts.small, x + 32, y + h - 12 - warn_h + 7, w - 64, kWarn,
                 trf("Objeto #{0} sin nombre: puede no existir en el juego. Pulsa A otra vez "
                     "para añadirlo.",
                     {std::to_string(g_picker.warn_id)}));
    }

    std::vector<Hint> hints{{kA, "A", tr("elegir")}, {kX, "X", tr("buscar")},
                            {kY, "Y", g_picker.named_only ? tr("ver sin nombre")
                                                         : tr("solo con nombre")},
                            {0, "L/R", tr("página")}};
    hints.push_back({kB, "B", g_picker.query.empty() ? tr("cancelar") : tr("borrar búsqueda")});
    draw_hints(hints);
}

void handle_picker_input(uint64_t down, uint64_t pressed) {
    const int count = static_cast<int>(g_picker.ids.size());
    if (down & kB) {
        if (!g_picker.query.empty()) {
            g_picker.query.clear();
            g_picker.warn_id = 0;
            rebuild_picker();
            set_status(tr("Búsqueda borrada"));
        } else {
            g_picker.active = false;
        }
        return;
    }
    if (down & kX) {
        std::string query = g_picker.query;
        if (ask_text(tr("Buscar objeto (nombre, número o #ID)"), query, query, false, 32, true)) {
            g_picker.query = query;
            g_picker.nav = ui::ListNav{};
            g_picker.warn_id = 0;
            rebuild_picker();
            if (!g_picker.query.empty())
                set_status(trf("{0} resultado(s) para «{1}»",
                               {std::to_string(g_picker.ids.size()), g_picker.query}));
        }
        return;
    }
    if (down & kY) {
        g_picker.named_only = !g_picker.named_only;
        g_picker.warn_id = 0;
        rebuild_picker();
        return;
    }
    if (count == 0) return;
    if (down & kA) {
        const uint16_t id = g_picker.ids[ui::clamp_index(g_picker.nav.selected, count)];
        const std::string& name = g.item_names[id];
        if (name.empty() && g_picker.warn_id != id) {
            g_picker.warn_id = id;
            set_status(tr("Objeto sin nombre: puede no existir en el juego. Pulsa A otra vez "
                          "para añadirlo"),
                       Level::Warn);
            return;
        }
        g_picker.warn_id = 0;
        SaveFile& save = g_editor.save;
        if (id >= save.item_limit()) {
            set_status(tr("Ese ID de objeto no existe en esta versión del save"), Level::Warn);
            return;
        }
        ItemSlot& item = save.item(g_picker.slot);
        int quantity = item.empty() ? 1 : item.count();
        if (quantity <= 0) quantity = 1;
        // A different item starts within the editable range; the same item
        // keeps a count above 99 that the save already had.
        if (item.item_id() != id) quantity = std::min(quantity, ui::kItemMax);
        item.set_item(id, quantity);
        save.mark_item_collected(id);
        save.mark_dirty();
        g_picker.active = false;
        set_status(trf("Ranura {0}: {1} ×{2}",
                       {ui::slot_label(g_picker.slot), item_label(id),
                        std::to_string(quantity)}),
                   Level::Ok);
        log_printf("item slot %s <- id=%u x%d", ui::slot_label(g_picker.slot).c_str(), id,
                   quantity);
        return;
    }
    const int page = std::max(1, g_geom[LPicker].visible - 1);
    if (down & (kUp | kDown | kL | kR)) g_picker.warn_id = 0;
    if (down & kUp) ui::nav_move(g_picker.nav, count, -1, pressed & kUp);
    else if (down & kDown) ui::nav_move(g_picker.nav, count, 1, pressed & kDown);
    else if (down & kL) ui::nav_move(g_picker.nav, count, -page, false);
    else if (down & kR) ui::nav_move(g_picker.nav, count, page, false);
    else if (down & kZL) ui::nav_home(g_picker.nav);
    else if (down & kZR) ui::nav_end(g_picker.nav, count);
}

// --------------------------------------------------------- dialogs: lines

void open_save_confirm() {
    const ui::Diff diff = current_diff();
    std::vector<Line> lines;
    for (const ui::DiffLine& line : diff.lines)
        lines.push_back(Line{(line.change ? "• " : "   ") + line.text, line.change ? kInk : kDim});
    lines.push_back(Line{"", kInk});
    lines.push_back(Line{trf("Antes de sustituir G00/CMNDAT.BIN se guarda una copia en {0}; el "
                             "fichero nuevo se escribe aparte y se verifica.",
                             {kBackupDir}),
                         kSoft});
    lines.push_back(Line{tr("Pokopia y el FTP/MTP deben estar cerrados."), kWarn});
    g_dialog_box.lines = wrap_lines(lines, g.fonts.small, 980);
    g_dialog_box.scroll = 0;
    g_editor.save_confirm = true;
}

std::string current_common_label(const RestorePlan& plan) {
    if (plan.current_state == CurrentCommon::Valid) return plan.current_version;
    return std::string(current_common_text(plan.current_state)) +
           (plan.current_state_text.empty() || plan.current_state == CurrentCommon::Absent
                ? std::string()
                : " (" + plan.current_state_text + ")");
}

void open_restore_confirm_lines() {
    const RestorePlan& plan = g_editor.plan;
    std::vector<Line> lines;
    lines.push_back(Line{trf("Carpeta del save: {0}", {plan.save_dir}), kInk});
    lines.push_back(Line{trf("CMNDAT.BIN actual: {0}", {current_common_label(plan)}),
                         plan.version_mismatch ? kBad : kSoft});
    if (plan.identical) {
        lines.push_back(
            Line{tr("El save ya coincide con este backup: no se escribirá nada."), kGood});
    } else if (!plan.full) {
        lines.push_back(Line{trf("Solo se reemplaza G00/CMNDAT.BIN ({0}); el resto del save no "
                                 "cambia.",
                                 {ui::format_size(plan.write_bytes)}),
                             kInk});
        if (plan.current_present)
            lines.push_back(Line{tr("Antes se guarda una copia verificada del CMNDAT.BIN actual en "
                                    "la carpeta de backups."),
                                 kSoft});
        lines.push_back(Line{tr("Se escribe CMNDAT.BIN.tmp, se comprueba y solo entonces sustituye "
                                "al actual. Si algo falla, el actual se queda (o como .old)."),
                             kSoft});
    } else {
        lines.push_back(Line{trf("1. Se extrae el ZIP ({0} fichero(s), {1}) a una carpeta temporal "
                                 "junto al save:",
                                 {std::to_string(plan.contents.size()),
                                  ui::format_size(plan.write_bytes)}),
                             kInk});
        lines.push_back(Line{trf("   {0}.restored-<fecha>", {plan.save_dir}), kDim});
        lines.push_back(Line{tr("2. El save actual se renombra a:"), kInk});
        lines.push_back(Line{trf("   {0}-old-<fecha>", {plan.save_dir}), kDim});
        lines.push_back(Line{tr("3. La carpeta temporal pasa a ser el save."), kInk});
        if (plan.complete)
            lines.push_back(Line{tr("No se borra nada: la carpeta -old es tu vuelta atrás. Bórrala "
                                    "a mano cuando compruebes que Pokopia carga."),
                                 kWarn});
        else
            lines.push_back(Line{tr("ZIP parcial: tras el cambio el save solo tendrá lo que trae "
                                    "el ZIP (puede faltar alguna zona). Lo anterior queda entero "
                                    "en -old: comprueba tus zonas en Pokopia antes de borrarla."),
                                 kWarn});
        if (!plan.extra.empty())
            lines.push_back(Line{trf("También quedan en -old (no son G00/B00/S00): {0} "
                                     "elemento(s).",
                                     {std::to_string(plan.extra.size())}),
                                 kSoft});
    }
    for (const std::string& note : plan.notes)
        lines.push_back(Line{trf("Nota: {0}", {note}), kSoft});
    if (!plan.identical) {
        std::string space =
            g_editor.free_known
                ? trf("Espacio necesario: {0}  ·  libre: {1}",
                      {ui::format_size(plan.needed_bytes), ui::format_size(g_editor.free_bytes)})
                : trf("Espacio necesario: {0}", {ui::format_size(plan.needed_bytes)});
        lines.push_back(Line{space, g_editor.free_known && g_editor.free_bytes < plan.needed_bytes
                                        ? kBad
                                        : kSoft});
    }
    lines.push_back(Line{tr("Pokopia y el FTP/MTP deben estar cerrados."), kSoft});
    const bool photo_edits = g_shots.file.loaded() && g_shots.file.is_edited();
    if ((g_editor.save.has_changes() || photo_edits) && !g_editor.recovery)
        lines.push_back(Line{plan.identical
                                 ? tr("El save ya es igual a este backup: no se recarga y los "
                                      "cambios sin guardar del editor SIGUEN pendientes (B para "
                                      "descartarlos).")
                                 : tr("Se perderán los cambios sin guardar del editor."),
                             kWarn});
    g_dialog_box.lines = wrap_lines(lines, g.fonts.small, 1000);
    g_dialog_box.scroll = 0;
}

// ------------------------------------------------------------- editor draw

void draw_save_confirm() {
    begin_overlay();
    const ui::Diff& diff = g_diff;
    draw_panel(120, 70, 1040, kHeight - kHintBar - 70 - 20, kCyan);
    draw_text(g.fonts.title, 156, 86, kInk, tr("¿Guardar estos cambios?"));
    draw_text(g.fonts.small, 156, 136, kSoft,
              trf("{0} cambio(s) en {1}",
                  {std::to_string(diff.changes), g_editor.save.path()}));
    draw_textbox(g_dialog_box, LDialog, g.fonts.small, 156, 170, 990,
                 kHeight - kHintBar - 20 - 190);
    std::vector<Hint> hints{{kA, "A", tr("guardar")}, {kB, "B", tr("volver a editar")}};
    if (textbox_overflows(g_dialog_box, LDialog)) hints.push_back({0, arrows_ud(), tr("desplazar")});
    draw_hints(hints);
}

void draw_restore_confirm() {
    if (g_editor.b_nav.selected >= static_cast<int>(g_editor.backups.size())) return;
    begin_overlay();
    const BackupInfo& info = g_editor.backups[g_editor.b_nav.selected];
    const RestorePlan& plan = g_editor.plan;
    draw_panel(100, 50, 1080, kHeight - kHintBar - 50 - 16, kWarn);
    draw_text(g.fonts.title, 136, 62, kWarn, tr("¿Restaurar este backup?"));
    draw_fit(g.fonts.body, 136, 110, 1010, kInk, info.name);
    const std::string kind =
        !plan.full          ? tr("solo G00/CMNDAT.BIN (en sitio)")
        : plan.complete     ? tr("ZIP completo · se extrae y se cambian carpetas")
        : plan.has_manifest ? tr("ZIP parcial · se extrae y se cambian carpetas")
                            : tr("ZIP sin inventario · se extrae y se cambian carpetas");
    draw_fit(g.fonts.small, 136, 140, 1010, kSoft,
             trf("{0}  ·  {1}  ·  {2}",
                 {kind, ui::format_size(info.size), backup_display_date(info)}));
    draw_fit(g.fonts.small, 136, 164, 1010, plan.version_mismatch ? kBad : kSoft,
             trf("Versión del backup: {0}  ·  partida actual: {1}",
                 {plan.backup_version, current_common_label(plan)}));
    fill_rect(136, 192, 1008, 1, kOff);
    draw_textbox(g_dialog_box, LDialog, g.fonts.small, 136, 200, 1010,
                 kHeight - kHintBar - 16 - 210 - (plan.version_mismatch ? 34 : 0));
    std::vector<Hint> hints;
    if (plan.version_mismatch) {
        draw_text(g.fonts.body, 136, kHeight - kHintBar - 52, kBad,
                  plan.current_state == CurrentCommon::Valid
                      ? tr("Cambia la versión del save: solo X restaura (A o B cancelan).")
                      : tr("El CMNDAT actual no se puede identificar: solo X lo reemplaza (A o B "
                           "cancelan)."));
        hints = {{kX, "X", tr("restaurar igualmente")}, {kB, "B", tr("cancelar")}};
    } else {
        hints = {{kA, "A", tr("restaurar")}, {kB, "B", tr("cancelar")}};
    }
    if (textbox_overflows(g_dialog_box, LDialog)) hints.push_back({0, arrows_ud(), tr("desplazar")});
    draw_hints(hints);
}

void draw_discard_prompt() {
    begin_overlay();
    const ui::Diff& diff = g_diff;
    draw_panel(200, 170, 880, 330, kWarn);
    draw_text(g.fonts.title, 236, 190, kWarn, tr("Cambios sin guardar"));
    draw_text(g.fonts.body, 236, 244, kInk,
              trf("{0} cambio(s) se perderán si sales ahora:", {std::to_string(diff.changes)}));
    int y = 284;
    int shown = 0;
    for (const ui::DiffLine& line : diff.lines) {
        if (!line.change) continue;
        if (shown == 4) {
            draw_text(g.fonts.small, 256, y, kDim,
                      trf("… y {0} más", {std::to_string(diff.changes - shown)}));
            break;
        }
        draw_fit(g.fonts.small, 256, y, 800, kSoft, "• " + line.text);
        y += 28;
        ++shown;
    }
    draw_hints({{kA, "A", tr("seguir editando")}, {kPlus, "+", tr("guardar")},
                {kB, "B", tr("salir sin guardar")}});
}

// True when [offset, offset+size) of the payload differs from the loaded one.
bool region_changed(size_t offset, size_t size) {
    const std::vector<uint8_t>& now = g_editor.save.payload();
    const std::vector<uint8_t>& was = g_editor.save.original_payload();
    if (!g_editor.save.loaded() || now.size() != was.size() || offset + size > now.size()) return false;
    return std::memcmp(now.data() + offset, was.data() + offset, size) != 0;
}

// Unsaved-change dot of each feature tab (cheap memcmp of its regions).
bool feature_tab_changed(int tab) {
    if (!feature_tabs_usable()) return false;
    using namespace features;
    switch (tab) {
    case kTabVillagers:
        return region_changed(0, kVillagerCount * kVillagerSize);
    case kTabAbilities:
        // Learning Surf/Glide and the food boosts, Dive and liquid absorption
        // are function flags (bytes 6..9, 15, 18, 19 of the flag block).
        return region_changed(kPlayerAbilitiesOffset, kPlayerAbilitiesSize) ||
               region_changed(kFunctionFlagsOffset + 6, 4) ||
               region_changed(kFunctionFlagsOffset + 15, 1) ||
               region_changed(kFunctionFlagsOffset + 18, 2);
    case kTabCatalogue:
        return region_changed(kPokedexOffset, kPokedexCount) ||
               region_changed(kHabitatOffset, kHabitatCount * kHabitatStride) ||
               region_changed(kRecipeOffset, kRecipeCount * kRecipeStride) ||
               region_changed(kCookingOffset, kCookingCount);
    case kTabPhotos:
        return region_changed(kPhotoHistoryOffset, features::kPhotoHistorySize) ||
               (g_shots.file.loaded() && g_shots.file.is_edited());
    case kTabFlags:
        return region_changed(kFunctionFlagsOffset, kFunctionFlagsSize);
    default:
        return false;
    }
}

void draw_tabs(const ui::Diff& diff) {
    const char* names[kTabCount] = {TR_NOOP("Monedas"),    TR_NOOP("Inventario"),
                                    TR_NOOP("Jugador"),    TR_NOOP("Backups"),
                                    TR_NOOP("Habitantes"), TR_NOOP("Habilidades"),
                                    TR_NOOP("Catálogo"),   TR_NOOP("Fotos"),
                                    TR_NOOP("Flags")};
    const bool collection = diff.changes > 0 && g_editor.save.newly_collected() > 0;
    bool changed[kTabCount] = {diff.coins, diff.inventory || collection, diff.name, false};
    for (int tab = kTabVillagers; tab <= kTabFlags; ++tab) changed[tab] = feature_tab_changed(tab);
    const std::vector<bool> available = tab_availability();
    // Nine tabs: small font and tight padding so they fit in 1280 px.
    int x = 24;
    for (int pos = 0; pos < kTabCount; ++pos) {
        const int i = kTabOrder[pos];
        const std::string label = std::string(tr(names[i])) + (changed[i] ? " •" : "");
        const int w = text_width(g.fonts.small, label) + 26;
        const bool on = g_editor.tab == i;
        fill_rect(x, kTopBar + 34, w, 42, on ? kDeck : kWell);
        if (on) {
            stroke_rect(x, kTopBar + 34, w, 42, kCyan);
            fill_rect(x, kTopBar + 72, w, 4, kCyan);
        }
        draw_text(g.fonts.small, x + 13, kTopBar + 45,
                  on ? kInk : (available[i] ? (changed[i] ? kWarn : kSoft) : kOff), label);
        add_hit(x, kTopBar + 34, w, 42, HitTab, LNone, i, 0);
        x += w + 6;
    }
}

void draw_coins_tab(int top, int height) {
    (void)height;
    SaveFile& save = g_editor.save;
    draw_text(g.fonts.small, 44, top + 18, kSoft, "Life Coins");
    if (!save.life_coins_editable()) {
        draw_text(g.fonts.body, 44, top + 48, kWarn,
                  tr("Este save (1.0.4) no guarda Life Coins editables."));
        return;
    }
    draw_text(g.fonts.title, 44, top + 44, kCyan, i18n_number(save.life_coins()));
    if (g_editor.base.coins_editable && g_editor.base.coins != save.life_coins())
        draw_text(g.fonts.small, 44, top + 92, kWarn,
                  trf("Al abrir: {0}  (sin guardar)", {i18n_number(g_editor.base.coins)}));
    const int y = top + 140;
    const char* rows[][2] = {
        {"← / →", TR_NOOP("−100 / +100 (mantén para repetir)")},
        {"↑ / ↓", nullptr},
        {"L / R", nullptr},
        {"X / Y", nullptr},
        {"A", TR_NOOP("escribir el valor exacto")},
    };
    // The numeric rows follow the language's thousands separator.
    const std::string k1 = i18n_number(1000), k10 = i18n_number(10000);
    const std::string numeric[5] = {"", "+" + k1 + " / −" + k1, "−" + k10 + " / +" + k10,
                                    "+" + k1 + " / −" + k1, ""};
    for (int i = 0; i < 5; ++i) {
        draw_text(g.fonts.small, 60, y + i * 30, kCyan, rows[i][0]);
        draw_text(g.fonts.small, 200, y + i * 30, kSoft,
                  rows[i][1] ? std::string(tr(rows[i][1])) : numeric[i]);
    }
    draw_text(g.fonts.small, 44, y + 5 * 30 + 16, kDim,
              tr("El juego guarda un entero de 32 bits; el editor no pasa de 9.999.999."));
}

void draw_inventory_tab(int top, int height) {
    SaveFile& save = g_editor.save;
    int occupied = 0;
    for (int i = 0; i < SaveFile::kInventoryCount; ++i)
        if (!save.item(i).empty()) ++occupied;
    // Filter bar.
    std::string bar;
    SDL_Color bar_color = kDim;
    if (inv_filter_active()) {
        const std::string query_part =
            g_editor.inv_query.empty() ? "" : trf(" «{0}»", {g_editor.inv_query});
        const std::string filter_part =
            g_editor.inv_filter == ui::SlotFilter::Occupied ? tr(" solo ocupadas")
            : g_editor.inv_filter == ui::SlotFilter::Empty  ? tr(" solo vacías")
                                                            : "";
        bar = trf("Filtro:{0}{1}  ·  {2} de 130  ·  B quita el filtro",
                  {query_part, filter_part, std::to_string(g_editor.inv_view.size())});
        bar_color = kCyan;
    } else {
        bar = trf("130 ranuras  ·  {0} ocupadas  ·  0-119 principal, B1-B10 barra secundaria  ·  "
                  "X busca o filtra",
                  {std::to_string(occupied)});
    }
    draw_fit(g.fonts.small, 44, top + 8, kWidth - 100, bar_color, bar);

    const int list_top = top + 34;
    const int visible = std::max(1, (top + height - 4 - list_top) / kRowHeight);
    const int count = static_cast<int>(g_editor.inv_view.size());
    ui::nav_fit(g_editor.inv_nav, count, visible);
    g_geom[LInventory] = Geom{visible, kRowHeight};
    for (int row = 0; row < visible; ++row) {
        const int index = g_editor.inv_nav.scroll + row;
        if (index >= count) break;
        const int slot = g_editor.inv_view[index];
        const ItemSlot& item = save.item(slot);
        const int y = list_top + row * kRowHeight;
        const bool selected = index == g_editor.inv_nav.selected;
        const bool secondary = slot >= kMainSlots;
        draw_row_bg(30, y + 1, kWidth - 64, kRowHeight - 2, selected,
                    secondary ? kDeep : SDL_Color{0, 0, 0, 0});
        // Separator between the 120 main slots and the secondary bar.
        if (secondary && (index == 0 || g_editor.inv_view[index - 1] < kMainSlots))
            fill_rect(30, y, kWidth - 64, 3, kCyan);
        draw_text(g.fonts.small, 44, y + 13, secondary ? kCyan : kDim, ui::slot_label(slot));
        if (item.empty()) {
            draw_text(g.fonts.body, 100, y + 8, kOff, tr("— vacía —"));
        } else {
            draw_fit(g.fonts.body, 100, y + 8, kWidth - 520, selected ? kInk : kSoft,
                     item_label(item.item_id()));
            draw_right(g.fonts.small, kWidth - 200, y + 13, kDim, "id " + std::to_string(item.item_id()));
            draw_right(g.fonts.body, kWidth - 80, y + 8, kCyan, "×" + std::to_string(item.count()));
        }
        if (slot_changed(slot)) draw_text(g.fonts.small, kWidth - 60, y + 13, kWarn, "•");
        add_hit(30, y + 1, kWidth - 64, kRowHeight - 2, HitRow, LInventory, index, 0);
    }
    draw_list_scrollbar(kWidth - 32, list_top, visible * kRowHeight, count, visible,
                        g_editor.inv_nav.scroll);
    if (count == 0)
        draw_text(g.fonts.body, 44, list_top + 12, kDim,
                  tr("Ninguna ranura coincide con el filtro. Pulsa B para quitarlo."));
}

void draw_player_tab(int top) {
    SaveFile& save = g_editor.save;
    draw_text(g.fonts.small, 44, top + 18, kSoft, tr("Jugador"));
    if (!save.name_valid()) {
        draw_text(g.fonts.body, 44, top + 48, kWarn,
                  tr("El nombre guardado no es UTF-8 válido o no tiene terminador."));
        draw_text(g.fonts.small, 44, top + 84, kDim,
                  tr("No se edita para no dañar el save; usa PokoHex si necesitas repararlo."));
        return;
    }
    draw_fit(g.fonts.title, 44, top + 44, kWidth - 100, kCyan,
             save.player_name().empty() ? tr("(sin nombre)") : save.player_name());
    if (g_editor.base.name != save.player_name())
        draw_fit(g.fonts.small, 44, top + 92, kWidth - 100, kWarn,
                 trf("Al abrir: «{0}»  (sin guardar)", {g_editor.base.name}));
    draw_text(g.fonts.small, 44, top + 130, kSoft,
              tr("A = cambiar nombre (máx. 24 bytes UTF-8, sin caracteres de control)"));
    draw_text(g.fonts.small, 44, top + 158, kDim,
              tr("Se actualizan las copias del nombre que coincidían con él al abrir el save."));
}

// The backup manifest stores why a copy is partial in Spanish (it is file
// content, see build_manifest in backup.cpp). Translate its known forms for
// display; the detail after the prefix (a save error) stays as written.
std::string manifest_reason_text(const std::string& reason) {
    static const char* const kExact[] = {TR_NOOP("falta G00/CMNDAT.BIN"),
                                         TR_NOOP("falta S00/SYDAT.BIN")};
    for (const char* text : kExact)
        if (reason == text) return tr(text);
    struct Prefixed {
        const char* prefix;
        const char* key;
    };
    static const Prefixed kPrefixed[] = {
        {"G00/CMNDAT.BIN no es válido: ", TR_NOOP("G00/CMNDAT.BIN no es válido: {0}")},
        {"hay copias .old pendientes: ", TR_NOOP("hay copias .old pendientes: {0}")},
    };
    for (const Prefixed& item : kPrefixed) {
        const size_t n = std::strlen(item.prefix);
        if (reason.compare(0, n, item.prefix) == 0) return trf(item.key, {reason.substr(n)});
    }
    return reason;
}

void draw_backups_tab(int top, int height) {
    int y = top + 10;
    if (g_editor.recovery) {
        std::string text =
            trf("MODO RECUPERACIÓN: {0}. Solo funciona esta pestaña: A restaura un backup, X "
                "crea uno del estado actual. No se puede editar ni guardar.",
                {g_editor.recovery_reason});
        if (g_editor.legacy_locked)
            text = trf("BLOQUEADA por una restauración 0.4/0.5 sin terminar ({0}). 0.6 no la "
                       "resuelve ni la toca: usa la versión anterior o el PC. Sin editar, "
                       "guardar, restaurar ni backups.",
                       {g_editor.legacy.path});
        const std::vector<Line> lines = wrap_lines({Line{text, kBad}}, g.fonts.small, kWidth - 100);
        for (size_t i = 0; i < lines.size() && i < 3; ++i) {
            draw_text(g.fonts.small, 44, y, kBad, lines[i].text);
            y += 22;
        }
        y += 4;
    }
    const BackupInfo* last_full = nullptr;
    for (const BackupInfo& info : g_editor.backups)
        if (info.full && !info.broken) {
            last_full = &info;
            break;
        }
    if (last_full)
        draw_fit(g.fonts.small, 44, y, kWidth - 100, kGood,
                 trf("Último backup ZIP: {0}  ·  {1}",
                     {backup_display_date(*last_full), ui::format_size(last_full->size)}));
    else
        draw_text(g.fonts.small, 44, y, kWarn,
                  tr("Aún no hay backups ZIP: pulsa X para crear uno."));
    std::string usage = trf("{0} backups  ·  {1} en total",
                            {std::to_string(g_editor.backups.size()),
                             ui::format_size(g_editor.backups_total)});
    if (g_editor.free_known)
        usage = trf("{0}  ·  libre en la SD: {1}",
                    {usage, ui::format_size(g_editor.free_bytes)});
    // Rough hint only (no automatic ZIP since 0.6): the selected backup plus a
    // margin. The exact need (extracted size, or current + new CMNDAT) is
    // computed by the plan and shown in the confirmation.
    const int sel = g_editor.b_nav.selected;
    const BackupInfo* chosen =
        sel < static_cast<int>(g_editor.backups.size()) ? &g_editor.backups[sel] : nullptr;
    const uint64_t needed = (chosen ? chosen->size : 0) + 16ull * 1024 * 1024;
    const bool low = g_editor.free_known && g_editor.free_bytes < needed;
    if (low)
        usage = trf("{0}  ·  poco espacio: borra backups viejos desde el PC", {usage});
    draw_fit(g.fonts.small, 44, y + 24, kWidth - 100, low ? kWarn : kSoft, usage);
    if (!g_editor.backups_error.empty())
        draw_fit(g.fonts.small, 44, y + 48, kWidth - 100, kBad, g_editor.backups_error);

    // List (left) + detail (right).
    const int list_top = y + (g_editor.backups_error.empty() ? 54 : 76);
    const int list_w = 720;
    const int row_h = 42;
    const int visible = std::max(1, (top + height - 6 - list_top) / row_h);
    const int count = static_cast<int>(g_editor.backups.size());
    ui::nav_fit(g_editor.b_nav, count, visible);
    g_geom[LBackups] = Geom{visible, row_h};
    if (count == 0)
        draw_fit(g.fonts.body, 44, list_top + 10, list_w - 20, kDim,
                 trf("Sin backups en {0}", {kBackupDir}));
    for (int row = 0; row < visible; ++row) {
        const int index = g_editor.b_nav.scroll + row;
        if (index >= count) break;
        const BackupInfo& info = g_editor.backups[index];
        const int ry = list_top + row * row_h;
        const bool selected = index == g_editor.b_nav.selected;
        draw_row_bg(30, ry + 1, list_w, row_h - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_text(g.fonts.small, 44, ry + 11, info.full ? kCyan : kDim, info.full ? "ZIP" : "CMNDAT");
        draw_text(g.fonts.small, 130, ry + 11, selected ? kInk : kSoft, backup_display_date(info));
        draw_right(g.fonts.small, 450, ry + 11, kSoft, ui::format_size(info.size));
        // Only the visible rows read their manifest (cached).
        SDL_Color state_color = kDim;
        const std::string state = backup_state_text(info, state_color);
        draw_text(g.fonts.small, 480, ry + 11, state_color, state);
        add_hit(30, ry + 1, list_w, row_h - 2, HitRow, LBackups, index, 0);
    }
    draw_list_scrollbar(30 + list_w + 4, list_top, visible * row_h, count, visible,
                        g_editor.b_nav.scroll);

    // Detail panel.
    const int dx = 30 + list_w + 20, dw = kWidth - 30 - dx, dh = top + height - 6 - list_top;
    fill_rect(dx, list_top, dw, dh, kDeep);
    stroke_rect(dx, list_top, dw, dh, kDeck);
    if (!chosen) {
        draw_text(g.fonts.small, dx + 16, list_top + 14, kDim, tr("Selecciona un backup."));
        return;
    }
    std::vector<Line> lines;
    lines.push_back(Line{chosen->name, kInk});
    lines.push_back(Line{trf("Tipo: {0}", {chosen->full ? tr("ZIP del save (G00/B00/S00)")
                                                       : tr("copia suelta de CMNDAT.BIN")}),
                         kSoft});
    lines.push_back(Line{trf("Fecha: {0}", {backup_display_date(*chosen)}), kSoft});
    lines.push_back(Line{trf("Tamaño: {0}", {ui::format_size(chosen->size)}), kSoft});
    SDL_Color state_color = kDim;
    const std::string state = backup_state_text(*chosen, state_color);
    lines.push_back(Line{trf("Estado: {0}", {state}), state_color});
    if (chosen->full && !chosen->broken) {
        const ManifestCache& m = manifest_for(*chosen);
        if (m.summary.ok) {
            if (!m.summary.complete && !m.summary.reason.empty())
                lines.push_back(Line{trf("Motivo: {0}", {manifest_reason_text(m.summary.reason)}),
                             kWarn});
            if (!m.summary.save_version.empty())
                lines.push_back(Line{trf("Versión del save: {0}", {m.summary.save_version}), kSoft});
            lines.push_back(Line{trf("{0} ficheros, {1} carpetas",
                                     {std::to_string(m.summary.files),
                                      std::to_string(m.summary.dirs)}),
                                 kSoft});
            if (!m.summary.app.empty())
                lines.push_back(Line{trf("Creado con {0}", {m.summary.app}), kDim});
        } else if (m.unreadable) {
            lines.push_back(Line{trf("El ZIP no se puede leer ({0}): no se puede restaurar.",
                                     {m.error}),
                                 kBad});
        } else if (m.no_manifest) {
            lines.push_back(Line{tr("Sin manifiesto de PokoEdit: se puede restaurar, pero no "
                                    "retira ficheros."),
                                 kWarn});
        } else if (!m.error.empty() || !m.summary.ok) {
            lines.push_back(Line{trf("Manifiesto ilegible o desconocido ({0}): al restaurar se "
                                     "revisará y puede rechazarse.",
                                     {m.error.empty() ? TR_NOOP("formato desconocido") : m.error}),
                                 kBad});
        }
    } else if (chosen->broken) {
        lines.push_back(Line{tr("Vacío o incompleto: no se puede restaurar."), kBad});
    } else {
        lines.push_back(Line{tr("Restaurar solo cambia G00/CMNDAT.BIN."), kDim});
    }
    lines.push_back(Line{trf("Carpeta: {0}/ (cópiala al PC por FTP/MTP o USB)", {kBackupDir}),
                         kDim});
    const std::vector<Line> wrapped = wrap_lines(lines, g.fonts.small, dw - 32);
    const int skip = TTF_FontLineSkip(g.fonts.small);
    for (size_t i = 0; i < wrapped.size(); ++i) {
        const int ly = list_top + 12 + static_cast<int>(i) * skip;
        if (ly + skip > list_top + dh) break;
        draw_text(g.fonts.small, dx + 16, ly, wrapped[i].color, wrapped[i].text);
    }
}

// ------------------------------------------------------------ feature tabs
//
// One file per PokoHex feature, included here (inside this anonymous
// namespace) so it can use every helper above. Each tab_<x>.inc defines:
//   void <x>_reset();          a save was (re)loaded: drop cached view state
//   void <x>_enter();          the tab was selected
//   void <x>_draw(int top, int height);
//   void <x>_hints(std::vector<Hint>& hints);   tab-specific hints only
//   void <x>_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep);
//   bool <x>_back();           B pressed: true if the tab consumed it
//   ui::ListNav* <x>_nav(int list, int& count);  for LFeat / LFeat2
//   void <x>_menu_choice(int id);  choice of a MenuFeature menu it opened
// tab_paint.inc is the inventory paint editor (menus with MenuPaint).
// Sub-tabs inside a feature tab (Habilidades, Catálogo, Fotos): a segmented
// header drawn by draw_subtabs(). ←/→ (a new press, never auto-repeat), Y or
// a tap on a segment switch them (subtab_input). Taps arrive as synthetic
// buttons kSubTabTap << index, which no controller produces.
constexpr uint64_t kSubTabTap = 1ull << 40;  // bits 40..47
constexpr int kSubTabMax = 8;
constexpr uint64_t kSubTabTapMask = 0xFFull << 40;

// Draws the segments from (x, y), h pixels tall; returns the x after the last.
int draw_subtabs(int x, int y, int h, const std::vector<std::string>& labels, int active) {
    for (int i = 0; i < static_cast<int>(labels.size()) && i < kSubTabMax; ++i) {
        const int w = text_width(g.fonts.small, labels[i]) + 30;
        const bool on = i == active;
        fill_rect(x, y, w, h, on ? kDeck : kWell);
        stroke_rect(x, y, w, h, on ? kCyan : kDeck);
        if (on) fill_rect(x, y + h - 3, w, 3, kCyan);
        draw_text(g.fonts.small, x + 15, y + (h - TTF_FontHeight(g.fonts.small)) / 2,
                  on ? kInk : kDim, labels[i]);
        add_hit(x, y, w, h, HitButton, LNone, i, kSubTabTap << i);
        x += w + 8;
    }
    return x;
}

// Width draw_subtabs() will use, to right-align the segments.
int subtabs_width(const std::vector<std::string>& labels) {
    int w = 0;
    for (const std::string& label : labels) w += text_width(g.fonts.small, label) + 38;
    return w;
}

// True when the input switched (or tried to switch) the sub-tab.
bool subtab_input(uint64_t down, uint64_t pressed, int count, int& current) {
    if (count <= 0) return false;
    if (down & kSubTabTapMask) {
        for (int i = 0; i < count && i < kSubTabMax; ++i)
            if (down & (kSubTabTap << i)) current = i;
        return true;
    }
    if (pressed & kLeft) {
        current = (current + count - 1) % count;
        return true;
    }
    if (pressed & kRight) {
        current = (current + 1) % count;
        return true;
    }
    if (down & (kLeft | kRight)) return true;  // held: no auto-repeat through sub-tabs
    if (down & kY) {
        current = (current + 1) % count;
        return true;
    }
    return false;
}

#include "tab_villagers.inc"
#include "tab_abilities.inc"
#include "tab_catalogue.inc"
#include "tab_photos.inc"
#include "tab_flags.inc"
#include "tab_paint.inc"

struct FeatureTab {
    int id;
    void (*reset)();
    void (*enter)();
    void (*draw)(int, int);
    void (*hints)(std::vector<Hint>&);
    void (*input)(uint64_t, uint64_t, uint32_t, const ui::Repeater&);
    bool (*back)();
    ui::ListNav* (*nav)(int, int&);
    void (*menu_choice)(int);
};

const FeatureTab kFeatureTabs[] = {
    {kTabVillagers, villagers_reset, villagers_enter, villagers_draw, villagers_hints,
     villagers_input, villagers_back, villagers_nav, villagers_menu_choice},
    {kTabAbilities, abilities_reset, abilities_enter, abilities_draw, abilities_hints,
     abilities_input, abilities_back, abilities_nav, abilities_menu_choice},
    {kTabCatalogue, catalogue_reset, catalogue_enter, catalogue_draw, catalogue_hints,
     catalogue_input, catalogue_back, catalogue_nav, catalogue_menu_choice},
    {kTabPhotos, photos_reset, photos_enter, photos_draw, photos_hints, photos_input,
     photos_back, photos_nav, photos_menu_choice},
    {kTabFlags, flags_reset, flags_enter, flags_draw, flags_hints, flags_input, flags_back,
     flags_nav, flags_menu_choice},
};

const FeatureTab* feature_tab(int tab) {
    for (const FeatureTab& entry : kFeatureTabs)
        if (entry.id == tab) return &entry;
    return nullptr;
}

const FeatureTab* active_feature_tab() {
    return g_editor.active && !g_editor.recovery ? feature_tab(g_editor.tab) : nullptr;
}

void tab_entered(int tab) {
    if (const FeatureTab* entry = feature_tab(tab)) entry->enter();
}

// A save was (re)loaded: every feature tab forgets its view, and the photo
// file is dropped (it is reloaded on demand from the new folder).
void feature_tabs_reset() {
    for (const FeatureTab& entry : kFeatureTabs) entry.reset();
    g_shots = Shots{};
}

void draw_editor() {
    SaveFile& save = g_editor.save;
    draw_chrome(tr("editor de saves de Pokémon Pokopia"));
    const ui::Diff& diff = g_diff;

    // Header: who · version · path, and the unsaved-changes badge.
    std::string badge;
    SDL_Color badge_color = kDim;
    if (g_editor.recovery) {
        badge = tr("MODO RECUPERACIÓN");
        badge_color = kBad;
    } else if (diff.changes > 0) {
        badge = trf("• {0} cambio(s) sin guardar", {std::to_string(diff.changes)});
        badge_color = kWarn;
    } else {
        badge = tr("sin cambios");
    }
    const int badge_w = text_width(g.fonts.small, badge);
    draw_right(g.fonts.small, kWidth - 28, kTopBar + 8, badge_color, badge);
    std::string header;
    if (g_editor.recovery) {
        header = g_editor.folder;
    } else {
        header = (save.name_valid() ? (save.player_name().empty() ? std::string(tr("(sin nombre)"))
                                                                : save.player_name())
                                    : std::string(tr("(nombre inválido)"))) +
                 "  ·  " + (save.layout() ? save.layout()->label : "?") + "  ·  " + save.path();
    }
    draw_fit(g.fonts.small, 28, kTopBar + 8, kWidth - 80 - badge_w, kSoft, header);

    draw_tabs(diff);
    const int top = kContentTop;
    const int height = kContentBottom - top;
    fill_rect(24, top, kWidth - 48, height, kWell);

    const FeatureTab* feature = active_feature_tab();
    if (feature) feature->draw(top, height);
    else if (g_editor.tab == 0) draw_coins_tab(top, height);
    else if (g_editor.tab == 1) draw_inventory_tab(top, height);
    else if (g_editor.tab == 2) draw_player_tab(top);
    else draw_backups_tab(top, height);

    std::string idle;
    SDL_Color idle_color = kDim;
    if (!g_editor.backup_path.empty()) {
        idle = trf("Último backup OK: {0}", {g_editor.backup_path});
        idle_color = kGood;
    } else {
        idle = tr("Cierra Pokopia y el FTP/MTP antes de guardar o restaurar.");
    }
    draw_status_strip(idle, idle_color);

    std::vector<Hint> hints;
    const Hint tabs{0, "ZL/ZR", tr("pestaña")};  // tabs are tapped directly
    const Hint save_hint{kPlus, "+", tr("guardar")};
    const Hint back{kB, "B", tr("volver")};
    if (feature) {
        feature->hints(hints);
        hints.push_back(tabs);
        hints.push_back(save_hint);
        if (std::none_of(hints.begin(), hints.end(), [](const Hint& h) { return h.button == kB; }))
            hints.push_back(back);
    } else if (g_editor.tab == 0) {
        hints = {{0, arrows_lr(), "±100"}, {0, arrows_ud(), "±" + i18n_number(1000)},
                 {0, "L/R", "±" + i18n_number(10000)}, {kA, "A", tr("exacto")}, tabs,
                 save_hint, back};
    } else if (g_editor.tab == 1) {
        const int slot = inv_selected_slot();
        const bool empty = slot < 0 || save.item(slot).empty();
        hints.push_back({kA, "A",
                         empty && !slot_changed(slot) ? tr("poner objeto") : tr("opciones")});
        if (!empty) hints.push_back({0, arrows_lr(), tr("cantidad")});
        if (!empty) hints.push_back({ui::kStickR, "R3", "99"});
        if (!empty) hints.push_back({kY, "Y", tr("vaciar")});
        hints.push_back({kX, "X", tr("buscar/filtro")});
        hints.push_back(tabs);
        hints.push_back(save_hint);
        hints.push_back({kB, "B", inv_filter_active() ? tr("quitar filtro") : tr("volver")});
    } else if (g_editor.tab == 2) {
        hints = {{kA, "A", tr("cambiar nombre")},
                 tabs,
                 {kMinus, "−", tr("backup ZIP")},
                 save_hint,
                 back};
    } else {
        if (!g_editor.legacy_locked) {
            hints.push_back({kA, "A", tr("restaurar…")});
            hints.push_back({kX, "X", tr("backup completo")});
        }
        hints.push_back({kY, "Y", tr("refrescar")});
        if (!g_editor.recovery) hints.push_back(tabs);
        if (!g_editor.recovery) hints.push_back(save_hint);
        hints.push_back(back);
    }
    draw_hints(hints);
}

// ---------------------------------------------------------- save / restore

// Blocks editing: only the Backups tab works until the save loads again.
void enter_recovery(const std::string& reason) {
    g_editor.recovery = true;
    g_editor.recovery_reason = reason;
    g_editor.save = SaveFile{};  // nothing loaded: nothing can be saved
    g_editor.tab = 3;
    g_editor.discard_prompt = false;
    g_editor.save_confirm = false;
    g_picker.active = false;
    if (g_menu.context == MenuSlot || g_menu.context == MenuFilter ||
        g_menu.context == MenuFeature || g_menu.context == MenuPaint)
        g_menu.active = false;
    feature_tabs_reset();
    take_base();
    log_printf("recovery mode: %s", reason.c_str());
}

// Loads G00/CMNDAT.BIN; on failure switches to recovery mode. The folder
// structure is checked first (also after a restore): a CMNDAT without S00
// never enables editing.
bool check_photo_journal(bool show_notice);

bool try_load_save(std::string& error) {
    if (check_photo_journal(false)) {
        error = tr("guardado de fotos sin confirmar: restaura el par y borra el journal");
        return false;
    }
    std::string why;
    if (!valid_save_folder(g_editor.folder, &why)) {
        error = trf("carpeta de save incompleta: {0}", {why});
        enter_recovery(error);
        return false;
    }
    if (!g_editor.save.load(join(g_editor.folder, "G00/CMNDAT.BIN"), error)) {
        enter_recovery(error);
        return false;
    }
    g_editor.recovery = false;
    g_editor.recovery_reason.clear();
    feature_tabs_reset();
    take_base();
    update_inv_view();
    return true;
}

// Looks for a restore journal of PokoEdit 0.4/0.5. Returns true when it
// names the open folder (or cannot be read): the folder stays locked in
// recovery mode. The journal is never resolved, changed or removed here.
bool check_legacy_journal(bool show_notice) {
    g_editor.legacy = legacy_journal_check(kBackupDir);
    g_editor.legacy_locked = legacy_journal_blocks(g_editor.legacy, g_editor.folder);
    if (!g_editor.legacy_locked) {
        if (g_editor.legacy.present)
            set_status(
                trf("Restauración 0.4/0.5 pendiente en otra carpeta: {0}",
                    {g_editor.legacy.save_dir}),
                Level::Warn);
        return false;
    }
    enter_recovery(tr("restauración de PokoEdit 0.4/0.5 sin terminar"));
    if (show_notice) {
        const std::string folder_line =
            g_editor.legacy.readable ? trf("\nCarpeta: {0}", {g_editor.legacy.save_dir})
                                     : std::string(tr("\n(no se puede leer qué carpeta)"));
        show_modal(trf("Hay una restauración de PokoEdit 0.4/0.5 sin terminar:\n{0}{1}\n\n"
                       "PokoEdit 0.6 ya no usa journals y no la resuelve. Termínala o deshazla "
                       "con la versión anterior de PokoEdit, o revisa el save y ese fichero desde "
                       "el PC. Hasta entonces esta carpeta queda bloqueada: no se puede editar, "
                       "guardar, restaurar ni crear backups.",
                       {g_editor.legacy.path, folder_line}),
                   false);
    }
    log_printf("legacy journal blocks %s: %s", g_editor.folder.c_str(), g_editor.legacy.path.c_str());
    return true;
}

// The pre-hash marker did not store a save folder: it may belong to any save
// in the backup folder, so it must be resolved by reviewing all of them.
bool legacy_photo_journal(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    return name == "photo-pair-journal.txt" || name == "photo-pair-journal.txt.tmp";
}

// A surviving photo-pair journal means SCSHDAT.BIN was (or may have been)
// replaced and CMNDAT.BIN not confirmed: the pair may disagree. Blocks the
// folder until the user restores from the backups and deletes the journal.
bool check_photo_journal(bool show_notice) {
    std::string error;
    std::string found;
    const JournalState state =
        photo_journal_state(kBackupDir, g_editor.folder, error, &found);
    if (state == JournalState::Absent) return false;
    enter_recovery(tr("guardado de fotos sin confirmar (journal en la SD)"));
    if (show_notice) {
        const std::string path =
            found.empty() ? photo_journal_path(kBackupDir, g_editor.folder) : found;
        const std::string detail =
            state == JournalState::Unknown
                ? trf("\nNo se puede comprobar el journal: {0}", {error})
                : std::string();
        if (legacy_photo_journal(path)) {
            show_modal(trf("Hay un journal de fotos antiguo (global, sin carpeta): {0}{1}\n\n"
                           "Bloquea todas las carpetas. Revisa las carpetas de save, restaura "
                           "un ZIP completo de las que estén mezcladas y borra ese journal a "
                           "mano desde el PC cuando todas estén bien. Hasta entonces no se puede "
                           "editar ni guardar.",
                           {path, detail}),
                       false);
        } else {
            show_modal(trf("Hay un guardado de fotos sin confirmar: PokoEdit no puede saber si "
                           "CMNDAT.BIN y SCSHDAT.BIN coinciden.\nJournal: {0} (o su .tmp){1}\n\n"
                           "Restaura un ZIP completo (SCSHDAT.BIN y CMNDAT.BIN de la misma "
                           "copia) desde Backups o el PC; no restaures solo uno de los dos. "
                           "Después borra ese journal desde el PC. Hasta entonces no se puede "
                           "editar ni guardar.",
                           {path, detail}),
                       false);
        }
    }
    log_printf("photo journal blocks %s: %s", g_editor.folder.c_str(), error.c_str());
    return true;
}

bool open_editor(const std::string& dir) {
    // The one spelling used to open, compare, archive, write and resolve.
    g_editor.folder = normalize_save_folder(dir);
    g_editor.active = true;
    g_modal.open = false;
    g_menu.active = false;
    g_picker.active = false;
    g_editor.inv_nav = ui::ListNav{};
    g_editor.inv_query.clear();
    g_editor.inv_filter = ui::SlotFilter::All;
    g_editor.discard_prompt = false;
    g_editor.save_confirm = false;
    g_editor.backup_path.clear();
    g_editor.restore_confirm = false;
    g_editor.legacy_locked = false;
    g_editor.recovery = false;
    g_editor.recovery_reason.clear();
    g_editor.b_nav = ui::ListNav{};
    g_editor.manifests.clear();
    refresh_backups();

    if (g.settings.last_dir != g_editor.folder) {
        g.settings.last_dir = g_editor.folder;
        save_settings();
    }

    // A 0.4/0.5 restore journal wins: loading now could promote a .old that
    // belongs to its interrupted transaction.
    if (check_legacy_journal(true)) return true;
    if (check_photo_journal(true)) return true;

    // Same structural check as the browser: a CMNDAT without S00 (or no
    // CMNDAT at all) is not a complete save, so it opens in recovery mode.
    std::string why;
    if (!valid_save_folder(g_editor.folder, &why)) {
        enter_recovery(trf("carpeta de save incompleta: {0}", {why}));
        log_printf("open %s: incomplete (%s), recovery mode", dir.c_str(), why.c_str());
        show_modal(trf("La carpeta no es un save completo ({0}).\n\nModo recuperación: solo la "
                       "pestaña Backups (restaurar o crear un backup). No se puede editar ni "
                       "guardar.",
                       {why}),
                   false);
        return true;
    }

    std::string error;
    if (!try_load_save(error)) {
        log_printf("open FAILED %s: %s (recovery mode)", dir.c_str(), error.c_str());
        show_modal(trf("No se pudo abrir el save:\n{0}\n\nModo recuperación: solo la pestaña "
                       "Backups (restaurar o crear un backup). No se puede editar ni guardar.",
                       {error}),
                   false);
        return true;
    }
    int items = 0;
    for (int i = 0; i < SaveFile::kInventoryCount; ++i)
        if (!g_editor.save.item(i).empty()) ++items;
    log_printf("open OK %s v%s coins=%d items=%d name_len=%zu", dir.c_str(),
               g_editor.save.layout() ? g_editor.save.layout()->label : "?",
               g_editor.save.life_coins(), items, g_editor.save.player_name().size());
    g_editor.tab = g_editor.save.life_coins_editable() ? 0 : 1;
    if (g_editor.save.recovered()) {
        show_modal(tr("Save recuperado desde CMNDAT.BIN.old (promoción interrumpida). Revisa los "
                      "datos y haz un backup completo con − antes de guardar."),
                   false);
        log_printf("open: recovered from .old");
    }
    if (!g_editor.save.life_coins_editable())
        set_status(tr("Save 1.0.4: monedas no editables; abre Inventario"), Level::Warn);
    if (is_file(g_editor.save.path() + ".tmp"))
        set_status(tr("Aviso: hay un CMNDAT.BIN.tmp huérfano; no se ha usado"), Level::Warn);
    return true;
}

// Re-reads the 0.4/0.5 journal before an operation that writes or archives
// the save. True (and recovery mode) while it locks this folder.
bool journal_blocks(const std::string& what) {
    if (!check_legacy_journal(false)) return false;
    set_status(trf("Carpeta bloqueada por una restauración 0.4/0.5: no se puede {0}. Usa la "
                   "versión anterior o el PC",
                   {what}),
               Level::Error);
    log_printf("blocked by journal: %s", what.c_str());
    return true;
}

// While a photo-pair journal exists only a full ZIP (both files) can be
// restored; a loose CMNDAT would leave the pair mixed and invite deleting the
// marker. Creating a full ZIP from the possibly mixed pair is blocked too.
bool photo_journal_blocks(const std::string& what) {
    std::string error;
    std::string found;
    JournalState state = JournalState::Unknown;
    try {
        state = photo_journal_state(kBackupDir, g_editor.folder, error, &found);
    } catch (const std::bad_alloc&) {
        state = JournalState::Unknown;
    }
    if (state == JournalState::Absent) return false;
    const std::string path =
        found.empty() ? photo_journal_path(kBackupDir, g_editor.folder) : found;
    if (legacy_photo_journal(path)) {
        show_modal(trf("El journal de fotos antiguo ({0}) es global y bloquea todas las "
                       "carpetas: no se puede {1} hasta revisarlas y borrarlo a mano desde el "
                       "PC.",
                       {path, what}),
                   false);
    } else {
        show_modal(trf("Hay un guardado de fotos sin confirmar ({0}): no se puede {1} hasta "
                       "restaurar un ZIP completo y borrar el journal desde el PC.",
                       {path, what}),
                   false);
    }
    set_status(tr("Guardado de fotos pendiente: operación bloqueada"), Level::Error);
    log_printf("blocked by photo journal: %s", what.c_str());
    return true;
}

void handle_full_backup() {
    if (g_editor.folder.empty()) {
        set_status(tr("No hay carpeta de save abierta"), Level::Warn);
        return;
    }
    // A half-restored save (0.4/0.5 journal) must not be archived (the
    // backend refuses too).
    if (journal_blocks(tr("crear un backup completo"))) return;
    if (photo_journal_blocks(tr("crear un backup completo"))) return;
    log_printf("full backup start: %s", g_editor.folder.c_str());
    std::string path;
    std::string error;
    const bool ok = with_progress(tr("Creando backup ZIP…"),
                                  tr("Cierra el juego. Leyendo G00/B00/S00…"),
                                  [&] { return backup_full_save(g_editor.folder, kBackupDir, path, error); });
    if (ok) {
        g_editor.backup_path = path;
        set_status(trf("Backup ZIP creado y verificado: {0}", {path}), Level::Ok);
        log_printf("full backup OK: %s", path.c_str());
    } else {
        show_modal(trf("No se pudo crear el backup completo:\n{0}", {error}), false);
        set_status(tr("El backup ZIP falló"), Level::Error);
        log_printf("full backup FAILED: %s", error.c_str());
    }
    refresh_backups();
}

// A: computes the plan and opens the confirmation (nothing is touched).
bool plan_has_photo_pair(const RestorePlan& plan) {
    bool cmndat = false;
    bool scshdat = false;
    for (const InventoryEntry& entry : plan.contents) {
        if (entry.name == "G00/CMNDAT.BIN" && entry.size > 0) cmndat = true;
        if (entry.name == "G00/SCSHDAT.BIN" && entry.size > 0) scshdat = true;
    }
    return cmndat && scshdat;
}

void prepare_restore_confirm() {
    if (g_editor.b_nav.selected >= static_cast<int>(g_editor.backups.size())) return;
    const BackupInfo info = g_editor.backups[g_editor.b_nav.selected];
    if (info.broken) {
        set_status(tr("Backup vacío o incompleto: no se puede restaurar"), Level::Error);
        return;
    }
    if (journal_blocks(tr("restaurar"))) return;
    if (!info.full && photo_journal_blocks(tr("restaurar solo CMNDAT.BIN"))) return;
    std::string error;
    const bool ok = with_progress(tr("Revisando el backup…"), info.name, [&] {
        g_editor.free_known = disk_free_bytes("sdmc:/", g_editor.free_bytes);
        return plan_restore(info.path, info.full, g_editor.folder, g_editor.plan, error);
    });
    if (!ok) {
        log_printf("restore plan FAILED %s: %s", info.path.c_str(), error.c_str());
        show_modal(trf("No se puede restaurar {0}:\n{1}", {info.name, error}), false);
        return;
    }
    std::string journal_error;
    bool journal = true;
    try {
        journal = photo_journal_state(kBackupDir, g_editor.folder, journal_error) != JournalState::Absent;
    } catch (const std::bad_alloc&) {
        journal = true;
    }
    if (journal && !plan_has_photo_pair(g_editor.plan)) {
        show_modal(tr("El ZIP no contiene G00/CMNDAT.BIN y G00/SCSHDAT.BIN con datos: no "
                       "sirve para recuperar un guardado de fotos sin confirmar. Usa un ZIP "
                       "completo de la misma copia."),
                   false);
        set_status(tr("ZIP sin el par de fotos: no se restaura"), Level::Error);
        return;
    }
    log_printf("restore plan %s: %s files=%zu bytes=%llu identical=%d mismatch=%d", info.path.c_str(),
               g_editor.plan.full ? "zip" : "cmndat", g_editor.plan.contents.size(),
               static_cast<unsigned long long>(g_editor.plan.write_bytes),
               g_editor.plan.identical ? 1 : 0, g_editor.plan.version_mismatch ? 1 : 0);
    open_restore_confirm_lines();
    g_editor.restore_confirm = true;
}

// Reloads the save after a restore; recovery mode if it does not load.
bool reload_after_restore(std::string& load_error) {
    if (!try_load_save(load_error)) {
        log_printf("restore reload FAILED: %s", load_error.c_str());
        return false;
    }
    if (g_editor.tab == 0 && !g_editor.save.life_coins_editable()) g_editor.tab = 1;
    return true;
}

// A full ZIP is only a valid repair if the restored SCSHDAT really opens and
// matches the restored CMNDAT version: a 1-byte or mixed file must not unlock.
bool restored_photo_pair_valid(const std::string& save_dir, uint32_t cmndat_version,
                               std::string& error) {
    ScreenshotSave shots;
    if (!shots.load(join(save_dir, "G00/SCSHDAT.BIN"), error)) return false;
    if (!photo_version_matches(cmndat_version, shots.version())) {
        error = tr("SCSHDAT.BIN es de otra versión que CMNDAT.BIN");
        return false;
    }
    return true;
}

void handle_restore(bool allow_version_change) {
    g_editor.restore_confirm = false;
    if (g_editor.b_nav.selected >= static_cast<int>(g_editor.backups.size())) return;
    const BackupInfo info = g_editor.backups[g_editor.b_nav.selected];
    if (!info.full && photo_journal_blocks(tr("restaurar solo CMNDAT.BIN"))) return;
    std::string journal_error;
    bool journal = true;
    try {
        journal = photo_journal_state(kBackupDir, g_editor.folder, journal_error) != JournalState::Absent;
    } catch (const std::bad_alloc&) {
        journal = true;
    }
    if (journal && !plan_has_photo_pair(g_editor.plan)) {
        show_modal(tr("El ZIP no contiene G00/CMNDAT.BIN y G00/SCSHDAT.BIN con datos: no "
                       "sirve para recuperar un guardado de fotos sin confirmar. Usa un ZIP "
                       "completo de la misma copia."),
                   false);
        set_status(tr("ZIP sin el par de fotos: no se restaura"), Level::Error);
        return;
    }
    log_printf("restore start: %s -> %s", info.path.c_str(), g_editor.folder.c_str());
    RestoreResult result;
    std::string error;
    RestoreOptions options;
    options.allow_version_change = allow_version_change;
    const bool ok = with_progress(tr("Restaurando…"),
                                  info.full ? tr("Extrayendo el ZIP a una carpeta temporal…")
                                            : tr("Validando el backup…"),
                                  [&] { return execute_restore(g_editor.plan, kBackupDir, options, result, error); });
    g_editor.discard_prompt = false;
    ui::RestoreReportInput in;
    in.ok = ok;
    in.level = !ok ? ui::RestoreLevel::Error
             : result.status == RestoreStatus::Ok ? ui::RestoreLevel::Ok
             : result.status == RestoreStatus::Warning ? ui::RestoreLevel::Warning
                                                       : ui::RestoreLevel::Error;
    in.changed = result.changed;
    in.full = info.full;
    in.complete = g_editor.plan.complete;
    in.name = info.name;
    in.error = ok ? std::string() : error;
    in.warning = result.warning;
    in.previous = result.previous;
    if (!ok) {
        log_printf("restore FAILED: %s", error.c_str());
        // The save was left as it was (or the error says where it is): the
        // editor keeps what it had loaded, except when the save is not in a
        // verified state (absent, unverified CMNDAT after a failed rollback).
        if (result.recovery || result.save_missing)
            enter_recovery(tr("restauración fallida: el save no está verificado (ver aviso)"));
    } else {
        log_printf("restore OK status=%d changed=%d files=%d previous=%s%s%s",
                   static_cast<int>(result.status), result.changed ? 1 : 0, result.files,
                   result.previous.c_str(), result.warning.empty() ? "" : " warning=",
                   result.warning.c_str());
        bool photo_pair_ok = true;
        if (journal && info.full) {
            std::string photo_error;
            bool valid = false;
            try {
                valid = restored_photo_pair_valid(g_editor.folder,
                                                  g_editor.plan.backup_version_raw,
                                                  photo_error);
            } catch (const std::bad_alloc&) {
                photo_error = tr("memoria insuficiente para comprobarlo");
            }
            if (!valid) {
                photo_pair_ok = false;
                if (!in.warning.empty()) in.warning += " ";
                in.warning += trf("El SCSHDAT.BIN restaurado no se puede abrir o no coincide "
                                  "con CMNDAT.BIN ({0}). NO borres el journal: restaura otra "
                                  "copia completa.",
                                  {photo_error});
                if (in.level == ui::RestoreLevel::Ok) in.level = ui::RestoreLevel::Warning;
            }
        }
        std::string journal_error;
        std::string journal_found;
        try {
            if (journal && photo_pair_ok &&
                photo_journal_state(kBackupDir, g_editor.folder, journal_error,
                                    &journal_found) != JournalState::Absent) {
                if (!in.warning.empty()) in.warning += " ";
                if (legacy_photo_journal(journal_found)) {
                    in.warning += tr("El journal de fotos antiguo es global: revisa todas las "
                                     "carpetas de save y bórralo a mano; no lo borres solo por "
                                     "esta restauración.");
                } else {
                    in.warning += tr("El journal de fotos sigue en la SD: bórralo desde el PC y "
                                     "vuelve a abrir el save.");
                }
            }
        } catch (const std::bad_alloc&) {
            // The reload below will still block on the journal.
        }
        if (result.changed) {
            if (!info.full && !result.previous.empty()) g_editor.backup_path = result.previous;
            in.reload_failed = !reload_after_restore(in.reload_error);
        }
    }
    const ui::RestoreReport report = ui::restore_report(in);
    show_modal(report.text, report.green);
    set_status(report.status, !ok ? Level::Error : report.success ? Level::Ok : Level::Warn);
    refresh_backups();
}

void handle_save_impl() {
    if (g_editor.recovery || !g_editor.save.loaded()) {
        set_status(tr("Modo recuperación: no se puede guardar"), Level::Warn);
        return;
    }
    if (journal_blocks(tr("guardar"))) return;
    // A failed SCSHDAT save can leave recovery_pending() set after changed_ is
    // empty; check it before deciding there is nothing to save, or the next +
    // would write CMNDAT while the pair is still unknown.
    if (g_shots.file.recovery_pending()) {
        show_modal(tr("SCSHDAT.BIN quedó en un estado desconocido en un guardado anterior.\n"
                      "Revísalo desde el PC y reabre el save. No se escribe nada."),
                   false);
        set_status(tr("Fotos en estado desconocido: no se guarda"), Level::Error);
        return;
    }
    if (g_shots.file.reopen_required()) {
        show_modal(tr("SCSHDAT.BIN se restauró en disco, pero no se pudo reconstruir en "
                      "memoria. Cierra el editor y vuelve a abrir el save antes de guardar; "
                      "no se escribe nada."),
                   false);
        set_status(tr("Fotos pendientes de reabrir: no se guarda"), Level::Error);
        return;
    }
    // A surviving journal means an earlier photo save wrote SCSHDAT.BIN and
    // never confirmed CMNDAT.BIN: no writes until the pair is restored and the
    // journal is removed from the PC.
    {
        std::string journal_error;
        std::string found;
        JournalState journal = JournalState::Unknown;
        try {
            journal = photo_journal_state(kBackupDir, g_editor.folder, journal_error, &found);
        } catch (const std::bad_alloc&) {
            journal_error = tr("memoria insuficiente para comprobar el journal de fotos");
        }
        if (journal != JournalState::Absent) {
            const std::string path =
                found.empty() ? photo_journal_path(kBackupDir, g_editor.folder) : found;
            if (legacy_photo_journal(path)) {
                show_modal(trf("Hay un journal de fotos antiguo (global): {0}\n{1}\n\nBloquea "
                               "todas las carpetas. Revisa las carpetas de save y bórralo a "
                               "mano desde el PC cuando todas estén bien. No se guarda nada.",
                               {path, journal_error}),
                           false);
            } else {
                show_modal(trf("Hay un guardado de fotos sin confirmar (journal: {0} o su "
                               ".tmp).\n{1}\n\nRestaura un ZIP completo (SCSHDAT.BIN y "
                               "CMNDAT.BIN de la misma copia) desde Backups o el PC; no "
                               "restaures solo uno de los dos. Después borra el journal desde "
                               "el PC. No se guarda nada.",
                               {path, journal_error}),
                           false);
            }
            set_status(tr("Guardado de fotos pendiente: no se guarda"), Level::Error);
            return;
        }
    }
    const bool photos =
        g_shots.file.loaded() &&
        (g_shots.file.is_edited() || g_shots.file.history_pending());
    if (!g_editor.save.has_changes() && !photos) {  // the same comparison the writers use
        set_status(tr("Sin cambios que guardar"));
        return;
    }
    // Photo Ops touch two files, written as one transaction:
    //  1. both files on the SD must still be the ones loaded (nothing written);
    //  2. SCSHDAT.BIN is saved (verified backup first);
    //  3. CMNDAT.BIN is saved; if that fails, SCSHDAT.BIN is put back from its
    //     verified backup, so the two files never disagree silently.
    std::string photo_backup;
    bool journal_pending = false;
    // Removes the journal once the pair is confirmed or definitely untouched.
    // Returns a warning when it survives (the save itself stays valid, but the
    // next + and the next load stay blocked until it is deleted from the PC).
    auto take_journal_down = [&]() -> std::string {
        if (!journal_pending) return std::string();
        std::string journal_error;
        bool removed = false;
        try {
            removed = photo_journal_remove(kBackupDir, g_editor.folder, journal_error);
        } catch (const std::bad_alloc&) {
            journal_error = tr("memoria insuficiente");
        }
        if (removed) {
            journal_pending = false;
            return std::string();
        }
        return trf("No se pudo retirar el journal de fotos ({0}): bórralo desde el PC antes "
                   "de volver a guardar.",
                   {journal_error});
    };
    // Before removing the journal, prove both files are still the ones this
    // transaction verified. Exclusive access is a precondition (the game and
    // FTP/MTP are closed): no sequence of reads can stop a writer that ignores
    // it. The reverse second pass narrows the window between the two reads.
    auto pair_disk_ok = [&](std::string& why) -> bool {
        try {
            if (!g_editor.save.disk_unchanged(why)) return false;
            if (journal_pending && !g_shots.file.disk_unchanged(why)) return false;
            if (journal_pending && !g_shots.file.disk_unchanged(why)) return false;
            if (!g_editor.save.disk_unchanged(why)) return false;
            return true;
        } catch (const std::bad_alloc&) {
            why = tr("memoria insuficiente para comprobarlo");
            return false;
        }
    };
    auto fail_pair_changed = [&](const std::string& why) {
        enter_recovery(tr("un fichero cambió durante el guardado"));
        show_modal(trf("El guardado terminó, pero al releer los ficheros cambió algo ({0}). "
                       "El journal sigue en la SD: restaura un ZIP completo y bórralo desde "
                       "el PC. No se guarda nada más.",
                       {why}),
                   false);
    };
    if (photos) {
        std::string check_error;
        if (!g_shots.file.disk_unchanged(check_error) ||
            !g_editor.save.disk_unchanged(check_error)) {
            show_modal(trf("No se guarda: {0}\n\nCierra Pokopia y el FTP/MTP, sal del editor y "
                           "vuelve a abrir el save. No se ha escrito nada.",
                           {check_error}),
                       false);
            set_status(tr("El save cambió en la SD: no se guarda"), Level::Error);
            log_printf("photo save precheck FAILED: %s", check_error.c_str());
            return;
        }
        log_printf("photo save start: %s", g_shots.file.path().c_str());
        if (g_shots.file.is_edited()) {
            // Marker before the first byte of SCSHDAT.BIN changes: even a crash
            // or an escaped bad_alloc now leaves the pair blocked on the SD.
            std::string journal_error;
            bool journal_ok = false;
            try {
                journal_ok = photo_journal_write(kBackupDir, g_editor.folder, journal_error);
            } catch (const std::bad_alloc&) {
                journal_error = tr("memoria insuficiente para preparar el journal de fotos");
            }
            if (!journal_ok) {
                show_modal(trf("No se guarda: {0}\n\nNo se ha escrito nada (tampoco "
                               "SCSHDAT.BIN).",
                               {journal_error}),
                           false);
                set_status(tr("No se pudo preparar el guardado de fotos"), Level::Error);
                return;
            }
            journal_pending = true;
        }
        std::string photo_error;
        bool photo_ok = false;
        try {
            photo_ok = with_progress(
                tr("Guardando fotos…"),
                tr("Copia de seguridad de SCSHDAT.BIN, escritura aparte y verificación…"),
                [&] { return g_shots.file.save(kBackupDir, photo_backup, photo_error); });
        } catch (const std::bad_alloc&) {
            photo_error = tr("memoria insuficiente al guardar SCSHDAT.BIN");
            photo_ok = false;
        }
        if (!photo_ok) {
            // Only when BOTH files are still exactly the loaded originals can
            // the journal be dropped: CMNDAT may have changed externally after
            // the initial precheck while SCSHDAT was never touched.
            bool photo_untouched = false;
            if (!g_shots.file.recovery_pending()) {
                std::string disk_error;
                try {
                    photo_untouched = g_shots.file.disk_unchanged(disk_error) &&
                                      g_editor.save.disk_unchanged(disk_error);
                } catch (const std::bad_alloc&) {
                    photo_untouched = false;
                }
            }
            if (!photo_untouched) {
                enter_recovery(tr("un fichero cambió durante el guardado de fotos"));
            }
            const std::string tail =
                photo_untouched
                    ? std::string(tr("\n\nNo se ha escrito nada (tampoco CMNDAT.BIN)."))
                    : std::string(tr("\n\nEl par CMNDAT/SCSHDAT no está confirmado (rutas "
                                     "arriba). Revísalo desde el PC."));
            std::string journal_note;
            if (photo_untouched) journal_note = take_journal_down();
            const std::string note =
                journal_note.empty() ? std::string() : "\n\n" + journal_note;
            show_modal(trf("No se pudo guardar SCSHDAT.BIN:\n{0}{1}{2}",
                           {photo_error, tail, note}),
                       false);
            set_status(tr("Error al guardar las fotos"), Level::Error);
            log_printf("photo save FAILED: %s", photo_error.c_str());
            return;
        }
        log_printf("photo save OK backup=%s", photo_backup.c_str());
        // Only a real SCSHDAT write can be rolled back; a history-only reset
        // returns from save() without touching the file.
        g_shots.committed = g_shots.file.can_rollback();
        if (!g_shots.file.warning().empty())
            show_modal(trf("Fotos guardadas y verificadas.\nAviso: {0}",
                           {g_shots.file.warning()}),
                       false);
        if (!g_editor.save.has_changes()) {
            // Only SCSHDAT is being written. CMNDAT was current before the
            // save; check it again before discarding the rollback copy.
            std::string after_check;
            if (!g_editor.save.disk_unchanged(after_check)) {
                // CMNDAT moved on its own: the pair cannot be confirmed, even
                // if SCSHDAT is put back. Enter recovery first (no allocation
                // can leave the editor writable) and keep the journal.
                std::string rb_error;
                bool rb = false;
                try {
                    rb = with_progress(
                        tr("Deshaciendo el guardado de fotos."),
                        tr("CMNDAT.BIN cambió durante el guardado: SCSHDAT.BIN vuelve a su copia."),
                        [&] { return g_shots.file.rollback_last_save(rb_error); });
                } catch (const std::bad_alloc&) {
                    rb_error = tr("memoria insuficiente al preparar el rollback");
                }
                const bool reopened = g_shots.file.reopen_required();
                if (rb) g_shots.committed = false;
                enter_recovery(tr("CMNDAT cambiado durante el guardado de fotos"));
                refresh_backups();
                if (rb) {
                    log_printf("photo rollback OK (CMNDAT changed during the save)");
                    show_modal(trf("CMNDAT.BIN cambió en la SD durante el guardado de fotos "
                                   "({0}). SCSHDAT.BIN se ha devuelto a como estaba y verificado. "
                                   "No se ha escrito CMNDAT y no se puede confirmar el par: "
                                   "restaura el save completo desde Backups o el PC. El journal "
                                   "de fotos sigue en la SD y bloquea hasta que lo borres.",
                                   {after_check}),
                               false);
                } else if (reopened) {
                    show_modal(trf("CMNDAT.BIN cambió en la SD durante el guardado de fotos "
                                   "({0}). SCSHDAT.BIN se restauró y verificó en disco, pero no "
                                   "se pudo recargar en memoria ({1}). Restaura el save completo "
                                   "desde Backups o el PC; el journal sigue bloqueando.",
                                   {after_check, rb_error}),
                               false);
                } else {
                    show_modal(trf("CMNDAT.BIN cambió en la SD durante el guardado de fotos "
                                   "({0}) y SCSHDAT.BIN no se pudo devolver: {1}. Restaura el "
                                   "save completo desde Backups o el PC.",
                                   {after_check, rb_error}),
                               false);
                }
                return;
            }
            std::string pair_error;
            if (!pair_disk_ok(pair_error)) {
                fail_pair_changed(pair_error);
                return;
            }
            const std::string journal_warning = take_journal_down();
            g_shots.file.forget_last_save();
            g_shots.committed = false;
            g_editor.discard_prompt = false;
            g_editor.backup_path = photo_backup;
            take_base();
            refresh_backups();
            if (!journal_warning.empty()) {
                show_modal(journal_warning, false);
                set_status(tr("Fotos guardadas; journal pendiente (ver aviso)"), Level::Warn);
            } else {
                set_status(tr("Fotos guardadas y verificadas. Ya puedes abrir Pokopia."),
                           Level::Ok);
            }
            return;
        }
    }
    log_printf("save start: %s", g_editor.save.path().c_str());
    std::string error;
    std::string backup;
    bool ok = false;
    std::string save_throw;
    try {
        ok = with_progress(
            tr("Guardando y verificando…"),
            tr("Copia de seguridad de CMNDAT.BIN, escritura aparte y verificación…"),
            [&] { return g_editor.save.save(kBackupDir, backup, error); });
    } catch (const std::bad_alloc&) {
        save_throw = tr("memoria insuficiente para guardar CMNDAT.BIN");
        ok = false;
    }
    if (ok) {
        std::string pair_error;
        if (!pair_disk_ok(pair_error)) {
            fail_pair_changed(pair_error);
            return;
        }
        g_editor.discard_prompt = false;
        if (g_shots.file.loaded()) g_shots.file.forget_last_save();
        g_shots.committed = false;  // both files agree again
        // The pair is confirmed: retire the photo journal. If it survives, the
        // save is still valid but the next + and the next load stay blocked.
        const std::string journal_warning = take_journal_down();
        if (backup.empty()) {
            g_editor.backup_path.clear();
            take_base();
            if (!journal_warning.empty()) {
                show_modal(journal_warning, false);
                set_status(tr("Sin cambios; journal pendiente (ver aviso)"), Level::Warn);
            } else {
                set_status(tr("Sin cambios reales que guardar"));
            }
            log_printf("save: no-op");
            return;
        }
        g_editor.backup_path = backup;
        take_base();
        refresh_backups();
        std::string save_note = g_editor.save.warning();
        if (!journal_warning.empty()) {
            if (!save_note.empty()) save_note += "\n";
            save_note += journal_warning;
        }
        if (!save_note.empty()) {
            // Saved and verified, but something is pending: never a silent OK.
            log_printf("save OK with warning: %s", save_note.c_str());
            show_modal(trf("Guardado y verificado.\nAviso: {0}", {save_note}), false);
            set_status(tr("Guardado, con limpieza pendiente (ver aviso)"), Level::Warn);
        } else {
            set_status(tr("Guardado y verificado. Ya puedes abrir Pokopia."), Level::Ok);
        }
        log_printf("save OK backup=%s", backup.c_str());
    } else {
        // A failed or interrupted save can leave CMNDAT.BIN in three states:
        // still the original, exactly the new file save() verified before the
        // failure, or something unknown. SCSHDAT.BIN is only rolled back when
        // CMNDAT.BIN is certainly the original; a finished promotion is adopted
        // as a completed save, and anything else stops with both copies named.
        SaveFile::DiskState cmndat_state = SaveFile::DiskState::Unknown;
        std::string state_error;
        try {
            cmndat_state = g_editor.save.disk_state(state_error);
        } catch (const std::bad_alloc&) {
            state_error = tr("memoria insuficiente para comprobar CMNDAT.BIN");
        }
        const std::string why = save_throw.empty() ? error : save_throw;
        if (cmndat_state == SaveFile::DiskState::NewVerified) {
            bool adopted = false;
            try {
                adopted = g_editor.save.adopt_pending(state_error);
            } catch (const std::bad_alloc&) {
                state_error = tr("memoria insuficiente para confirmar CMNDAT.BIN");
            }
            if (adopted) {
                std::string pair_error;
                if (!pair_disk_ok(pair_error)) {
                    fail_pair_changed(pair_error);
                    return;
                }
                log_printf("save OK on disk after: %s", why.c_str());
                g_editor.discard_prompt = false;
                if (g_shots.file.loaded()) g_shots.file.forget_last_save();
                g_shots.committed = false;
                const std::string journal_warning = take_journal_down();
                g_editor.backup_path = backup;
                take_base();
                refresh_backups();
                std::string save_note = g_editor.save.warning();
                if (!journal_warning.empty()) {
                    if (!save_note.empty()) save_note += "\n";
                    save_note += journal_warning;
                }
                if (!save_note.empty()) {
                    show_modal(trf("Guardado y verificado.\nAviso: {0}", {save_note}), false);
                    set_status(tr("Guardado, con limpieza pendiente (ver aviso)"), Level::Warn);
                } else {
                    set_status(tr("Guardado y verificado. Ya puedes abrir Pokopia."), Level::Ok);
                }
                log_printf("save OK backup=%s", backup.c_str());
                return;
            }
            enter_recovery(tr("CMNDAT.BIN sin confirmar tras la adopción"));
            const std::string journal_note =
                journal_pending ? tr(" El journal de fotos sigue bloqueando.") : std::string();
            show_modal(trf("CMNDAT.BIN parecía ser el nuevo fichero verificado, pero el editor "
                           "no pudo confirmarlo en la SD ({0}): puede haber cambiado. No se "
                           "escribe nada más: cierra y vuelve a abrir el save. Backup de "
                           "CMNDAT.BIN: {1}.{2}",
                           {state_error, backup, journal_note}),
                       false);
            return;
        }
        if (cmndat_state == SaveFile::DiskState::Unknown) {
            enter_recovery(tr("CMNDAT.BIN en estado desconocido"));
            show_modal(trf("No se pudo confirmar el estado de CMNDAT.BIN en la SD.\n{0}\n{1}\n\n"
                           "No se toca ningún fichero más: el par CMNDAT/SCSHDAT no está "
                           "confirmado. Restaura el save completo desde Backups o el PC "
                           "(copia verificada de CMNDAT.BIN: {2}{3}).",
                           {why, state_error,
                            backup.empty() ? tr("ninguna") : backup,
                            photo_backup.empty()
                                ? std::string()
                                : trf("; copia verificada de SCSHDAT.BIN: {0}", {photo_backup})}),
                       false);
            return;
        }
        // CMNDAT.BIN is still the original one: rolling back SCSHDAT.BIN is safe.
        if (photos && g_shots.file.can_rollback()) {
            // SCSHDAT.BIN is already written: put it back so both files agree.
            std::string rollback_error;
            bool rolled_back = false;
            bool rollback_threw = false;
            try {
                rolled_back = with_progress(
                    tr("Deshaciendo el guardado de fotos…"),
                    tr("CMNDAT.BIN falló: SCSHDAT.BIN vuelve a su copia verificada…"),
                    [&] { return g_shots.file.rollback_last_save(rollback_error); });
            } catch (const std::bad_alloc&) {
                rollback_threw = true;
                rollback_error = tr("memoria insuficiente al preparar el rollback de SCSHDAT.BIN");
            }
            if (rollback_threw && g_shots.file.reopen_required()) {
                // The rollback reached the end (disk restored and verified) but
                // the in-memory reload failed. Keep the journal: only a reopen
                // can confirm the pair, and CMNDAT was not re-read after it.
                g_shots.committed = false;
                refresh_backups();
                log_printf("photo rollback restored but reload failed: %s",
                           rollback_error.c_str());
                show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nSCSHDAT.BIN se ha "
                               "restaurado y verificado en disco, pero no se pudo recargar en "
                               "memoria ({1}). Cierra y vuelve a abrir el save completo; el "
                               "journal sigue en la SD: si los datos son correctos, bórralo "
                               "desde el PC; si no, restaura un ZIP completo. + está bloqueado.",
                               {why, rollback_error}),
                           false);
                set_status(tr("Error al guardar"), Level::Error);
                return;
            }
            if (rollback_threw) {
                // Never claim "the SD is as before": the rollback may not have
                // started, and SCSHDAT.BIN can still hold the new photos.
                const bool unknown = g_shots.file.recovery_pending();
                enter_recovery(tr("rollback de SCSHDAT.BIN incompleto"));
                refresh_backups();
                show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nEl rollback de "
                               "SCSHDAT.BIN no se completó ({1}).\n{2}\nCopia verificada de "
                               "CMNDAT.BIN: {3}\nCopia verificada de SCSHDAT.BIN: {4}\nNo se "
                               "escribe nada más.",
                               {why, rollback_error,
                                unknown ? tr("El estado de SCSHDAT.BIN no está confirmado: "
                                             "revísalo desde el PC antes de tocar nada.")
                                        : tr("SCSHDAT.BIN conserva el guardado de fotos: "
                                             "restáuralo desde su copia verificada antes de "
                                             "seguir."),
                                backup.empty() ? tr("ninguna") : backup, photo_backup}),
                           false);
                return;
            }
            if (rolled_back) {
                g_shots.committed = false;
                // Another writer may replace either file while SCSHDAT is
                // restored: only a fresh matching read of both confirms the pair.
                std::string after_rollback;
                if (!pair_disk_ok(after_rollback)) {
                    enter_recovery(tr("un fichero cambió durante el rollback de fotos"));
                    log_printf("photo rollback OK but a file changed: %s",
                               after_rollback.c_str());
                    show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nSCSHDAT.BIN se ha "
                                   "devuelto a como estaba y verificado, pero al releer los "
                                   "ficheros cambió algo ({1}). No se puede confirmar el par: "
                                   "restaura un ZIP completo y borra el journal. No se puede "
                                   "volver a guardar hasta entonces.",
                                   {why, after_rollback}),
                               false);
                } else {
                    const std::string journal_warning = take_journal_down();
                    log_printf("photo rollback OK");
                    std::string note = journal_warning;
                    if (!note.empty()) note = "\n\n" + note;
                    show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nSCSHDAT.BIN (fotos) se ha "
                                   "devuelto a como estaba y se ha verificado: la SD queda como antes. "
                                   "Los cambios siguen pendientes.{1}",
                                   {why, note}),
                               false);
                }
            } else if (g_shots.file.reopen_required()) {
                g_shots.committed = false;
                log_printf("photo rollback restored but reload failed: %s",
                           rollback_error.c_str());
                show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nSCSHDAT.BIN se ha "
                               "restaurado y verificado en disco, pero no se pudo recargar en "
                               "memoria ({1}). Cierra y vuelve a abrir el save completo; el "
                               "journal sigue en la SD: si los datos son correctos, bórralo "
                               "desde el PC; si no, restaura un ZIP completo. + está bloqueado.",
                               {why, rollback_error}),
                           false);
            } else if (g_shots.file.recovery_pending()) {
                enter_recovery(tr("rollback de SCSHDAT.BIN en estado desconocido"));
                log_printf("photo rollback FAILED (unknown): %s", rollback_error.c_str());
                show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nEl rollback de "
                               "SCSHDAT.BIN falló y su estado no está confirmado ({1}).\nCopia "
                               "verificada de SCSHDAT.BIN: {2}\nNo se puede volver a guardar "
                               "hasta reabrir o restaurar el par.",
                               {why, rollback_error, photo_backup}),
                           false);
            } else {
                enter_recovery(tr("rollback de SCSHDAT.BIN fallido"));
                log_printf("photo rollback FAILED: %s", rollback_error.c_str());
                show_modal(trf("No se pudo guardar CMNDAT.BIN:\n{0}\n\nY no se pudo devolver "
                               "SCSHDAT.BIN a como estaba:\n{1}\nCopia verificada de SCSHDAT.BIN: "
                               "{2}\nLos dos ficheros no coinciden: restaura el save completo "
                               "desde Backups o el PC y borra el journal. No se puede volver a "
                               "guardar hasta entonces.",
                               {why, rollback_error, photo_backup}),
                           false);
            }
            refresh_backups();
        } else {
            // A history-only reset did not write SCSHDAT, so there is nothing
            // to roll back; the CMNDAT edit stays pending for a retry.
            show_modal(trf("No se pudo guardar:\n{0}", {why}), false);
        }
        set_status(tr("Error al guardar"), Level::Error);
        log_printf("save FAILED: %s", error.c_str());
    }
}

// Last-resort barrier: if an allocation escapes the save transaction, never
// leave the editor able to edit: the photo journal on the SD (when SCSHDAT was
// written) keeps the pair blocked even across a restart.
void handle_save() {
    try {
        handle_save_impl();
    } catch (const std::bad_alloc&) {
        // Block first, without building any string: a second allocation failure
        // must not leave the editor writable (a photo journal, when SCSHDAT was
        // written, also blocks the next load).
        g_editor.recovery = true;
        g_editor.recovery_reason.clear();
        g_editor.tab = 3;
        g_editor.discard_prompt = false;
        g_editor.save_confirm = false;
        g_editor.restore_confirm = false;
        g_picker.active = false;
        g_menu.active = false;
        try {
            g_editor.save = SaveFile{};
            feature_tabs_reset();
            enter_recovery(tr("memoria insuficiente durante el guardado"));
        } catch (const std::bad_alloc&) {
            // Already blocked: the reason stays empty.
        }
    }
}

// +: shows the diff first (if enabled), or saves directly.
void request_save() {
    if (g_editor.recovery || !g_editor.save.loaded()) {
        set_status(tr("Modo recuperación: no se puede guardar"), Level::Warn);
        return;
    }
    if (journal_blocks(tr("guardar"))) return;
    const ui::Diff diff = current_diff();
    if (diff.changes == 0) {  // reconciled with has_changes(): nothing is written
        set_status(tr("Sin cambios que guardar"));
        return;
    }
    if (g.settings.confirm_save) open_save_confirm();
    else handle_save();
}

// ------------------------------------------------------------ editor input

void edit_coins_exact() {
    SaveFile& save = g_editor.save;
    std::string text = std::to_string(save.life_coins());
    if (!ask_text(tr("Life Coins (0 a 9.999.999)"), text, text, true, 9, true)) return;
    int64_t value = 0;
    switch (ui::parse_number(text, 0, ui::kCoinsMax, value)) {
    case ui::NumberParse::Ok:
        save.set_life_coins(static_cast<int32_t>(value));
        set_status(trf("Monedas: {0}", {i18n_number(value)}), Level::Ok);
        break;
    case ui::NumberParse::Clamped:
        save.set_life_coins(static_cast<int32_t>(value));
        set_status(tr("Recortado al máximo: 9.999.999"), Level::Warn);
        break;
    case ui::NumberParse::Empty:
        set_status(tr("Valor vacío: no se cambia nada"), Level::Warn);
        break;
    default:
        set_status(trf("Valor no válido «{0}»: escribe solo cifras", {text}), Level::Error);
        break;
    }
}

void edit_quantity_exact(int slot) {
    ItemSlot& item = g_editor.save.item(slot);
    if (item.empty()) return;
    std::string text = std::to_string(item.count());
    if (!ask_text(tr("Cantidad (1 a 99)"), text, text, true, 3, true)) return;
    int64_t value = 0;
    const ui::NumberParse parsed = ui::parse_number(text, 1, ui::kItemMax, value);
    // A count above 99 already in the save, accepted untouched: keep it.
    if (parsed == ui::NumberParse::Clamped && text == std::to_string(item.count())) {
        set_status(trf("Cantidad sin cambios ({0}, por encima de 99)", {text}));
        return;
    }
    switch (parsed) {
    case ui::NumberParse::Ok:
    case ui::NumberParse::Clamped:
        if (value != item.count()) {
            item.set_item(item.item_id(), static_cast<int>(value));
            g_editor.save.mark_dirty();
        }
        set_status(value == ui::kItemMax
                       ? trf("Cantidad: {0} (máximo)", {std::to_string(value)})
                       : trf("Cantidad: {0}", {std::to_string(value)}),
                   Level::Ok);
        break;
    case ui::NumberParse::TooSmall:
        set_status(tr("Mínimo 1; para vaciar la ranura usa Y"), Level::Warn);
        break;
    case ui::NumberParse::Empty:
        set_status(tr("Valor vacío: no se cambia nada"), Level::Warn);
        break;
    default:
        set_status(trf("Valor no válido «{0}»: escribe solo cifras", {text}), Level::Error);
        break;
    }
}

void set_quantity(int slot, int count) {
    ItemSlot& item = g_editor.save.item(slot);
    if (item.empty() || count == item.count()) return;  // do not mark an empty slot dirty
    item.set_item(count == 0 ? 0 : item.item_id(), count);
    g_editor.save.mark_dirty();
}

void open_slot_menu(int slot) {
    const ItemSlot& item = g_editor.save.item(slot);
    const bool full = !item.empty();
    const std::string now =
        full ? item_label(item.item_id()) + " ×" + std::to_string(item.count()) : tr("vacía");
    const std::string title =
        slot < kMainSlots ? trf("Ranura {0}  ·  {1}", {ui::slot_label(slot), now})
                          : trf("Barra {0}  ·  {1}", {ui::slot_label(slot), now});
    ui::menu_open(g_menu, MenuSlot, title,
                  {{tr("Cambiar objeto…"), "", 1, true},
                   {tr("Cantidad exacta…"), "1-99", 2, full},
                   {tr("Cantidad 99"), "R3", 3, full},
                   {tr("Vaciar ranura"), "Y", 4, full},
                   {tr("Deshacer cambios de esta ranura"), "", 5, slot_changed(slot)},
                   {tr("Pintura…"), paint_summary(slot), 6, paint_available(slot)}});
}

void open_filter_menu() {
    const ui::SlotFilter f = g_editor.inv_filter;
    ui::menu_open(g_menu, MenuFilter, tr("Buscar y filtrar el inventario"),
                  {{tr("Buscar por nombre o ID…"),
                    g_editor.inv_query.empty() ? "" : "«" + g_editor.inv_query + "»", 1, true},
                   {tr("Todas las ranuras"), f == ui::SlotFilter::All ? tr("actual") : "", 2, true},
                   {tr("Solo ocupadas"), f == ui::SlotFilter::Occupied ? tr("actual") : "", 3,
                    true},
                   {tr("Solo vacías"), f == ui::SlotFilter::Empty ? tr("actual") : "", 4, true},
                   {tr("Quitar filtro y búsqueda"), "", 5, inv_filter_active()}});
}

void handle_menu_choice(int id) {
    const int context = g_menu.context;
    if (context == MenuShortcuts) {
        g_menu.active = false;
        if (id >= 0 && id < static_cast<int>(g_shortcut_paths.size())) {
            const std::string& path = g_shortcut_paths[id];
            if (path == g.settings.last_dir) browser_go(parent_of(path), path);
            else browser_go(path);
        }
        return;
    }
    if (context == MenuSettings) {
        if (id == 1) g.settings.confirm_save = !g.settings.confirm_save;
        else if (id == 2) {
            g.settings.touch = !g.settings.touch;
            g_touch_init.wanted = g.settings.touch;
            // Off at start: activated now, the first time it is turned on.
            if (g.settings.touch && !g.touch_ready) {
                g.touch_ready = touch_activate();
                if (!g.touch_ready)
                    set_status(tr("La pantalla táctil no está disponible"), Level::Warn);
            }
        } else if (id == 3) g.settings.last_dir.clear();
        else if (id == 4 && g.settings.lang != "en" && !g_i18n_ok) {
            // Without the English table the menus would stay in Spanish while
            // the names switched: keep one language.
            set_status("English no disponible / not available (romfs:/lang/en)", Level::Warn);
        } else if (id == 4) {
            const bool to_en = g.settings.lang != "en";
            Lang lang = Lang::Es;
            i18n_parse(to_en ? "en" : "es", lang);
            i18n_set_lang(lang);
            g.settings.lang = to_en ? "en" : "es";
            // Reload or invalidate every cache that holds a name before the
            // next frame draws it.
            load_item_names();
            bool reload_failed = false;
            std::string reload_error;
            if (g_gamedata_ok) {
                if (!game_data_reload(reload_error)) {
                    reload_failed = true;
                    g_gamedata_error = reload_error;
                    log_printf("game data reload FAILED: %s", reload_error.c_str());
                }
            } else if (game_data_load("romfs:/data", reload_error)) {
                // The startup load failed (e.g. a table missing in the other
                // language): the tabs that need the tables work again.
                g_gamedata_ok = true;
                g_gamedata_error.clear();
                log_printf("game data loaded on language switch");
            } else {
                reload_failed = true;
                g_gamedata_error = reload_error;
                log_printf("game data load FAILED: %s", reload_error.c_str());
            }
            g_editor.inv_view_ok = false;
            if (g_picker.active) rebuild_picker();
            // The browser keeps the reason a folder is not a save (compared with
            // tr() when drawn): rescan it so the reasons use the new language.
            if (!g_browser.dir.empty()) refresh_browser(g_browser);
            // The feature tabs cache names in their filtered views. A full
            // reset also drops their menus and the 48/82.7 MB photo file, so it is
            // only safe while nothing is pending; otherwise invalidate just
            // the name-bound views, which rebuild on their next draw/enter.
            const bool photos_edited = g_shots.file.loaded() && g_shots.file.is_edited();
            if (!g_editor.save.has_changes() && !photos_edited) {
                feature_tabs_reset();
            } else {
                g_villagers.valid = false;
                g_flags.valid = false;
                g_cat.view_ok = false;
                for (bool& ready : g_cat.ids_ready) ready = false;
                // The id lists of these tabs are filtered by "has a name";
                // clearing them makes the tabs rebuild from the new tables.
                g_ab_reaction_public.clear();
                g_ab_reactions.clear();
                g_photos_tab.ops.clear();
                g_photos_tab.styles.clear();
            }
            if (reload_failed)
                set_status(tr("Idioma cambiado, pero los datos del juego no se recargaron"),
                           Level::Warn);
            else
                set_status(trf("Idioma cambiado a {0}", {to_en ? "English" : "español"}),
                           Level::Ok);
        }
        save_settings();
        const int keep = g_menu.nav.selected;
        g_menu.items = settings_items();
        g_menu.title = tr("Ajustes (sdmc:/switch/PokoEdit/settings.ini)");
        g_menu.nav.selected = ui::clamp_index(keep, static_cast<int>(g_menu.items.size()));
        return;
    }
    const int slot = inv_selected_slot();
    if (context == MenuSlot) {
        g_menu.active = false;
        if (slot < 0) return;
        if (id == 1) open_picker(slot);
        else if (id == 2) edit_quantity_exact(slot);
        else if (id == 3) set_quantity(slot, 99);
        else if (id == 4) set_quantity(slot, 0);
        else if (id == 5 && slot < static_cast<int>(g_editor.base_items.size())) {
            g_editor.save.item(slot) = g_editor.base_items[slot];
            g_editor.save.mark_dirty();
            set_status(trf("Ranura {0} como al abrir", {ui::slot_label(slot)}), Level::Ok);
        } else if (id == 6) paint_open(slot);
        return;
    }
    // Feature tab and paint menus stay open unless the handler closes them
    // (they may switch to a submenu).
    if (context == MenuFeature) {
        if (const FeatureTab* feature = active_feature_tab()) feature->menu_choice(id);
        else g_menu.active = false;
        return;
    }
    if (context == MenuPaint) {
        paint_menu_choice(id);
        return;
    }
    if (context == MenuFilter) {
        g_menu.active = false;
        if (id == 1) {
            std::string query = g_editor.inv_query;
            if (ask_text(tr("Buscar en el inventario (nombre, ID o ranura)"), query, query, false,
                         32, true))
                set_inv_filter(query, g_editor.inv_filter);
        } else if (id == 2) set_inv_filter(g_editor.inv_query, ui::SlotFilter::All);
        else if (id == 3) set_inv_filter(g_editor.inv_query, ui::SlotFilter::Occupied);
        else if (id == 4) set_inv_filter(g_editor.inv_query, ui::SlotFilter::Empty);
        else if (id == 5) set_inv_filter("", ui::SlotFilter::All);
    }
}

void handle_menu_input(uint64_t down) {
    int chosen = 0;
    if (ui::menu_input(g_menu, down, chosen) == ui::MenuResult::Chosen) handle_menu_choice(chosen);
}

ui::OverlayFlags overlay_flags() {
    ui::OverlayFlags f;
    f.modal = g_modal.open;
    f.restore_confirm = g_editor.active && g_editor.restore_confirm;
    f.save_confirm = g_editor.active && g_editor.save_confirm;
    f.discard = g_editor.active && g_editor.discard_prompt;
    f.menu = g_menu.active;
    f.picker = g_editor.active && g_picker.active;
    return f;
}

void leave_editor() {
    g_editor.active = false;
    g_editor.discard_prompt = false;
    // Frees the 48/82.7 MB photo file and cached textures; reopening reloads.
    feature_tabs_reset();
    refresh_browser(g_browser);
}

void handle_editor_base(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    SaveFile& save = g_editor.save;
    // Exactly one action per frame: + saves, B backs out. Never both.
    if (down & kPlus) {
        request_save();
        return;
    }
    if (down & kMinus) {
        handle_full_backup();
        return;
    }
    if (down & kB) {
        if (g_editor.tab == 1 && inv_filter_active()) {
            set_inv_filter("", ui::SlotFilter::All);
            set_status(tr("Filtro quitado"));
            return;
        }
        if (const FeatureTab* feature = active_feature_tab())
            if (feature->back()) return;
        if (current_diff().changes > 0) {
            g_editor.discard_prompt = true;
            return;
        }
        leave_editor();
        return;
    }
    if (down & kZL) {
        switch_tab(-1);
        return;
    }
    if (down & kZR) {
        switch_tab(1);
        return;
    }
    if (g_editor.recovery) g_editor.tab = 3;  // nothing else is editable

    if (const FeatureTab* feature = active_feature_tab()) {
        feature->input(down, pressed, now, rep);
        return;
    }

    if (g_editor.tab == 3) {
        const int count = static_cast<int>(g_editor.backups.size());
        const int page = std::max(1, g_geom[LBackups].visible - 1);
        if (down & kUp) ui::nav_move(g_editor.b_nav, count, -1, pressed & kUp);
        else if (down & kDown) ui::nav_move(g_editor.b_nav, count, 1, pressed & kDown);
        else if (down & kL) ui::nav_move(g_editor.b_nav, count, -page, false);
        else if (down & kR) ui::nav_move(g_editor.b_nav, count, page, false);
        else if (down & kA) {
            if (count == 0) set_status(tr("No hay backups que restaurar"), Level::Warn);
            else prepare_restore_confirm();
        } else if (down & kX) {
            handle_full_backup();
        } else if (down & kY) {
            g_editor.manifests.clear();
            refresh_backups();
            set_status(tr("Lista de backups actualizada"));
        }
        return;
    }

    if (g_editor.tab == 2) {
        if (down & kA) {
            if (!save.name_valid()) {
                set_status(tr("Nombre inválido: no se edita"), Level::Error);
                return;
            }
            std::string name = save.player_name();
            if (ask_text(tr("Nombre del jugador"), name, name, false, 24)) {
                std::string error;
                if (name == save.player_name()) {
                    set_status(tr("Nombre sin cambios"));
                } else if (save.set_player_name(name, error)) {
                    set_status(tr("Nombre actualizado"), Level::Ok);
                    log_printf("name changed len=%zu", name.size());
                } else {
                    set_status(trf("Error: {0}", {error}), Level::Error);
                    log_printf("name FAILED: %s", error.c_str());
                }
            }
        }
        return;
    }

    if (g_editor.tab == 0) {
        if (!save.life_coins_editable()) return;
        if (down & kA) {
            edit_coins_exact();
            return;
        }
        int64_t delta = 0;
        if (down & kLeft) delta = -100;
        else if (down & kRight) delta = 100;
        else if (down & kUp) delta = 1000;
        else if (down & kDown) delta = -1000;
        else if (down & kX) delta = 1000;
        else if (down & kY) delta = -1000;
        else if (down & kL) delta = -10000;
        else if (down & kR) delta = 10000;
        else return;  // one action per frame; opening the tab changes nothing
        const int32_t coins = save.life_coins();
        const int32_t value = ui::step_coins(coins, delta);
        if (value != coins) save.set_life_coins(value);
        else
            set_status(value == 0 ? tr("Ya está en 0")
                                  : tr("Ya está en el máximo (9.999.999)"));
        return;
    }

    // Inventory.
    const int count = static_cast<int>(g_editor.inv_view.size());
    const int page = std::max(1, g_geom[LInventory].visible - 1);
    if (down & kX) {
        open_filter_menu();
        return;
    }
    if (down & (kUp | kDown | kL | kR)) {
        if (down & kUp) ui::nav_move(g_editor.inv_nav, count, -1, pressed & kUp);
        else if (down & kDown) ui::nav_move(g_editor.inv_nav, count, 1, pressed & kDown);
        else if (down & kL) ui::nav_move(g_editor.inv_nav, count, -page, false);
        else ui::nav_move(g_editor.inv_nav, count, page, false);
        return;
    }
    const int slot = inv_selected_slot();
    if (slot < 0) return;
    ItemSlot& item = save.item(slot);
    if (down & kA) {
        // An emptied slot still offers "undo" through the menu.
        if (item.empty() && !slot_changed(slot)) open_picker(slot);
        else open_slot_menu(slot);
        return;
    }
    if (item.empty()) return;  // do not mark an empty slot as dirty
    if (down & kY) {
        const std::string was = item_label(item.item_id());
        set_quantity(slot, 0);
        set_status(trf("Ranura {0} vaciada ({1}). Deshacer: A > opciones",
                       {ui::slot_label(slot), was}),
                   Level::Warn);
        return;
    }
    if (down & ui::kStickR) {  // R3: straight to the maximum
        if (item.count() == ui::kItemMax) set_status(tr("Ya tiene 99"));
        else {
            set_quantity(slot, ui::kItemMax);
            set_status(item_label(item.item_id()) + " ×99", Level::Ok);
        }
        return;
    }
    if (down & (kLeft | kRight)) {
        const uint64_t button = (down & kLeft) ? kLeft : kRight;
        const int step = ui::accel_step(rep.held_ms(button, now));
        set_quantity(slot, ui::step_quantity(item.count(), button == kLeft ? -step : step));
    }
}

void handle_editor_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    switch (ui::top_overlay(overlay_flags())) {
    case ui::Overlay::Modal:
        modal_input(down);
        return;
    case ui::Overlay::RestoreConfirm: {
        const ui::DialogKind kind = g_editor.plan.version_mismatch
                                        ? ui::DialogKind::RestoreMismatch
                                        : ui::DialogKind::RestoreConfirm;
        const ui::Action action = ui::dialog_action(kind, down);
        if (action == ui::Action::Accept) handle_restore(false);
        else if (action == ui::Action::Force) handle_restore(true);
        else if (action == ui::Action::Cancel) {
            g_editor.restore_confirm = false;
            set_status(tr("Restauración cancelada"));
        } else scroll_box(g_dialog_box, LDialog, action);
        return;
    }
    case ui::Overlay::SaveConfirm: {
        const ui::Action action = ui::dialog_action(ui::DialogKind::SaveConfirm, down);
        if (action == ui::Action::Accept) {
            g_editor.save_confirm = false;
            handle_save();
        } else if (action == ui::Action::Cancel) {
            g_editor.save_confirm = false;
        } else scroll_box(g_dialog_box, LDialog, action);
        return;
    }
    case ui::Overlay::Discard: {
        const ui::Action action = ui::dialog_action(ui::DialogKind::Discard, down);
        if (action == ui::Action::Cancel) g_editor.discard_prompt = false;
        else if (action == ui::Action::Save) {
            g_editor.discard_prompt = false;
            request_save();
        } else if (action == ui::Action::Discard) {
            log_printf("discard unsaved changes");
            leave_editor();
        }
        return;
    }
    case ui::Overlay::Menu:
        handle_menu_input(down);
        return;
    case ui::Overlay::Picker:
        handle_picker_input(down, pressed);
        return;
    case ui::Overlay::None:
        handle_editor_base(down, pressed, now, rep);
        return;
    }
}

// ----------------------------------------------------------- browser input

void handle_browser_input(uint64_t down, uint64_t pressed, bool& running) {
    if (g_modal.open) {
        modal_input(down);
        return;
    }
    if (g_menu.active) {
        handle_menu_input(down);
        return;
    }
    Browser& b = g_browser;
    const int count = static_cast<int>(b.names.size());
    const int page = std::max(1, g_geom[LBrowser].visible - 1);
    if (down & kPlus) {
        running = false;
        return;
    }
    if (down & kUp) ui::nav_move(b.nav, count, -1, pressed & kUp);
    else if (down & kDown) ui::nav_move(b.nav, count, 1, pressed & kDown);
    else if (down & kL) ui::nav_move(b.nav, count, -page, false);
    else if (down & kR) ui::nav_move(b.nav, count, page, false);
    else if (down & kA) {
        if (count == 0) return;
        const int index = ui::clamp_index(b.nav.selected, count);
        const std::string path = b.paths[index];
        if (b.names[index] == "..") {
            browser_up();
        } else if (browser_row_is_save(index)) {
            if (!b.valid_save[index]) log_printf("open in recovery: %s", path.c_str());
            open_editor(path);
        } else if (is_dir(path)) {
            browser_go(path);
        }
    } else if (down & kX) {
        if (b.dir_valid) {
            open_editor(b.dir);
        } else if (b.dir_recoverable) {
            // Incomplete (no CMNDAT, or no S00): recovery mode, Backups only.
            log_printf("open in recovery: %s (%s)", b.dir.c_str(), b.dir_why.c_str());
            open_editor(b.dir);
        } else {
            set_status(trf("Esta carpeta no es un save: {0}. Elige la que contiene G00 y S00.",
                           {b.dir_why}),
                       Level::Warn);
            log_printf("not a save: %s (%s)", b.dir.c_str(), b.dir_why.c_str());
        }
    } else if (down & kB) {
        browser_up();
    } else if (down & kY) {
        open_shortcuts_menu();
    } else if (down & ui::kMinus) {
        open_settings_menu();
    }
}

// ------------------------------------------------------------------- touch

ui::ListNav* nav_for(int list, int& count) {
    switch (list) {
    case LBrowser:
        count = static_cast<int>(g_browser.names.size());
        return &g_browser.nav;
    case LInventory:
        count = static_cast<int>(g_editor.inv_view.size());
        return &g_editor.inv_nav;
    case LPicker:
        count = static_cast<int>(g_picker.ids.size());
        return &g_picker.nav;
    case LBackups:
        count = static_cast<int>(g_editor.backups.size());
        return &g_editor.b_nav;
    case LMenu:
        count = static_cast<int>(g_menu.items.size());
        return &g_menu.nav;
    case LFeat:
    case LFeat2:
        if (const FeatureTab* feature = active_feature_tab()) return feature->nav(list, count);
        count = 0;
        return nullptr;
    default:
        count = 0;
        return nullptr;
    }
}

// What a vertical drag scrolls right now.
int drag_target() {
    if (!g_editor.active) {
        if (g_modal.open) return LModal;
        return g_menu.active ? LMenu : LBrowser;
    }
    switch (ui::top_overlay(overlay_flags())) {
    case ui::Overlay::Modal: return LModal;
    case ui::Overlay::RestoreConfirm:
    case ui::Overlay::SaveConfirm: return LDialog;
    case ui::Overlay::Menu: return LMenu;
    case ui::Overlay::Picker: return LPicker;
    case ui::Overlay::Discard: return LNone;
    case ui::Overlay::None: break;
    }
    if (g_editor.tab == 1) return LInventory;
    if (g_editor.tab == 3) return LBackups;
    if (active_feature_tab()) return LFeat;
    return LNone;
}

int g_drag_accum = 0;
ui::TapTarget g_last_tap;  // row hit by the previous tap (screen, list, row)
// Screen where the previous tap landed (any target): the second tap of a
// double tap never presses a button of a screen the first tap opened.
bool g_have_tap_screen = false;
uint64_t g_tap_screen = 0;

// Screen context for ui::InputGate and tap targets: browser or editor, top
// overlay, tab and recovery mode.
uint64_t screen_key() {
    uint64_t overlay = 0;
    if (g_editor.active) overlay = static_cast<uint64_t>(ui::top_overlay(overlay_flags()));
    else if (g_modal.open) overlay = static_cast<uint64_t>(ui::Overlay::Modal);
    else if (g_menu.active) overlay = static_cast<uint64_t>(ui::Overlay::Menu);
    uint64_t key = g_editor.active ? 1 : 0;
    key = key * 16 + overlay;
    key = key * 16 + static_cast<uint64_t>(g_editor.active ? g_editor.tab : 0);
    key = key * 2 + (g_editor.active && g_editor.recovery ? 1 : 0);
    key = key * 16 + static_cast<uint64_t>(g_menu.active ? g_menu.context : 0);
    // Every menu opening is a new screen: a second tap of the gesture that
    // opened a confirmation must not accept it (same row, same context).
    key = key * 4096 + (g_menu.active ? (g_menu.serial & 4095u) : 0);
    return key;
}

// Turns a touch event into buttons (chips, double taps) or direct changes
// (row selection, tab switch, scrolling). Uses what was on screen last frame.
void apply_touch(const ui::TouchEvent& ev, uint64_t& down) {
    if (ev.kind == ui::TouchEvent::Drag) {
        const int target = drag_target();
        if (target == LNone) return;
        const int rows = ui::drag_rows(g_drag_accum, ev.dy, g_geom[target].row_h);
        if (!rows) return;
        if (target == LModal || target == LDialog) {
            TextBox& box = target == LModal ? g_modal_box : g_dialog_box;
            box.scroll = ui::scroll_clamp(box.scroll + rows, static_cast<int>(box.lines.size()),
                                          g_geom[target].visible);
            return;
        }
        int count = 0;
        if (ui::ListNav* nav = nav_for(target, count))
            ui::nav_scroll(*nav, count, g_geom[target].visible, rows);
        return;
    }
    if (ev.kind != ui::TouchEvent::Tap && ev.kind != ui::TouchEvent::DoubleTap) return;
    g_drag_accum = 0;
    const ui::TapTarget previous = g_last_tap;
    g_last_tap = ui::TapTarget{};
    const uint64_t tap_screen = screen_key();
    const bool have_previous_screen = g_have_tap_screen;
    const uint64_t previous_screen = g_tap_screen;
    g_have_tap_screen = true;
    g_tap_screen = tap_screen;
    for (auto it = g_prev_hits.rbegin(); it != g_prev_hits.rend(); ++it) {
        const SDL_Rect& r = it->rect;
        if (ev.x < r.x || ev.x >= r.x + r.w || ev.y < r.y || ev.y >= r.y + r.h) continue;
        if (it->kind == HitButton) {
            if (ui::button_tap_acts(ev.kind == ui::TouchEvent::DoubleTap, have_previous_screen,
                                    previous_screen, tap_screen))
                down |= it->button;
            else
                log_printf("touch: second tap of a gesture ignored on a new screen");
        } else if (it->kind == HitTab) {
            if (g_editor.active && ui::top_overlay(overlay_flags()) == ui::Overlay::None)
                select_tab(it->index);
        } else {
            int count = 0;
            ui::ListNav* nav = nav_for(it->list, count);
            if (!nav || it->index >= count) return;
            const bool already = nav->selected == it->index;
            const ui::TapTarget now{screen_key(), it->list, it->index};
            nav->selected = it->index;
            g_last_tap = now;
            // Menus act on one tap; lists select on the first tap and open on
            // a double tap on that same row (or a tap on the selected row).
            if (ui::row_tap_acts(ev.kind == ui::TouchEvent::DoubleTap, previous, now, already,
                                 it->list == LMenu, it->list != LBackups))
                down |= kA;
        }
        return;
    }
}

}  // namespace

int main(void) {
    log_open("sdmc:/switch/PokoEdit/PokoEdit.log");
    log_printf("PokoEdit %s start", kPokoEditVersion);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);
    // Settings first: with touch off, SDL_Init must not even try to activate
    // the touch screen.
    ui::settings_load(kSettingsPath, g.settings);
    g_touch_init.wanted = g.settings.touch;

    if (!init_ui(g)) {
        log_printf("init_ui FAILED");
        consoleInit(nullptr);
        std::printf("PokoEdit no pudo inicializar SDL2.\n"
                    "PokoEdit could not initialize SDL2.\n");
        consoleUpdate(nullptr);
        svcSleepThread(4000000000ULL);
        consoleExit(nullptr);
        log_close();
        return 1;
    }

    Result romfs_rc = romfsInit();
    // Translations are optional: a failed load only means the UI stays in
    // Spanish (the source language and the lookup keys are Spanish).
    if (R_SUCCEEDED(romfs_rc)) {
        std::string i18n_error;
        g_i18n_ok = i18n_load("romfs:/lang", i18n_error);
        if (!g_i18n_ok) log_printf("i18n FAILED (Spanish kept): %s", i18n_error.c_str());
    }
    // The saved language must be active before the item names and the game
    // tables are read: both pick their file from it. English is the default
    // (also for a new settings file); without its table everything stays
    // Spanish (UI, names and the setting shown).
    Lang startup_lang = Lang::En;
    if (!i18n_parse(g.settings.lang, startup_lang)) startup_lang = Lang::En;
    if (startup_lang == Lang::En && !g_i18n_ok) {
        startup_lang = Lang::Es;
        g.settings.lang = "es";
    }
    i18n_set_lang(startup_lang);
    load_item_names();
    if (R_FAILED(romfs_rc) || !g_catalog_ok)
        set_status(tr("Catálogo no disponible: el selector mostrará IDs"), Level::Warn);
    g_gamedata_ok = !R_FAILED(romfs_rc) && game_data_load("romfs:/data", g_gamedata_error);
    if (!g_gamedata_ok) {
        if (g_gamedata_error.empty()) g_gamedata_error = tr("romfs no disponible");
        log_printf("game data FAILED: %s", g_gamedata_error.c_str());
        set_status(tr("Datos del juego no disponibles: solo monedas, inventario y jugador"),
                   Level::Warn);
    }
    // SDL_Init already asked for the touch screen through the wrapper (only
    // if the setting allowed it); this reuses that single attempt.
    g.touch_ready = touch_activate();
    log_printf("ui ready, romfs=0x%x catalog=%d touch=%d arrows=%d lang=%s", romfs_rc,
               g_catalog_ok ? 1 : 0, g.touch_ready ? 1 : 0, g.glyphs.arrows ? 1 : 0,
               i18n_code(i18n_lang()));

    if (!g.settings.last_dir.empty() && is_dir(g.settings.last_dir))
        browser_go(parent_of(g.settings.last_dir), g.settings.last_dir);
    else
        browser_go(default_dir());
    log_printf("start dir: %s", g_browser.dir.c_str());

    ui::Repeater repeater;
    ui::InputGate gate;
    ui::TouchTracker touch;
    bool running = true;
    while (running && appletMainLoop()) {
        padUpdate(&pad);
        const uint32_t now = SDL_GetTicks();
        const uint64_t held = ui::fold_stick(padGetButtons(&pad));
        const bool touch_on = g.touch_ready && g.settings.touch;
        HidTouchScreenState touch_state{};
        const bool touching =
            touch_on && hidGetTouchScreenStates(&touch_state, 1) > 0 && touch_state.count > 0;
        bool void_touch = false;
        if (g.swallow_input) {
            repeater.reset(held);
            g.swallow_input = false;
            void_touch = true;  // back from a blocking call (keyboard, progress)
        }
        // Last frame changed screen/tab/overlay: held buttons stop acting, and
        // a finger already down (from before a confirmation or modal opened)
        // must be lifted; only a new touch can press the new screen.
        if (gate.update(screen_key(), held, repeater)) void_touch = true;
        if (void_touch && touch_on) touch.cancel(touching);
        uint64_t down = repeater.update(held, now, kRepeatMask);
        uint64_t pressed = repeater.pressed();

        if (touch_on) {
            const ui::TouchEvent ev =
                touch.update(touching, touching ? static_cast<int>(touch_state.touches[0].x) : 0,
                             touching ? static_cast<int>(touch_state.touches[0].y) : 0, now);
            apply_touch(ev, down);
            // A tapped tab switched screens this frame: nothing held acts on it.
            if (gate.update(screen_key(), held, repeater)) down = pressed = 0;
        }

        if (g_editor.active) update_inv_view();
        if (!g_editor.active) handle_browser_input(down, pressed, running);
        else handle_editor_input(down, pressed, now, repeater);

        g_hits.clear();
        if (!g_editor.active) {
            draw_browser();
            if (g_menu.active) draw_menu();
            if (g_modal.open) draw_modal();
        } else {
            update_inv_view();
            g_diff = current_diff();  // once per frame, shared by every draw
            draw_editor();
            switch (ui::top_overlay(overlay_flags())) {
            case ui::Overlay::Picker: draw_picker(); break;
            case ui::Overlay::Menu:
                if (g_picker.active) draw_picker();
                draw_menu();
                break;
            case ui::Overlay::Discard: draw_discard_prompt(); break;
            case ui::Overlay::SaveConfirm: draw_save_confirm(); break;
            case ui::Overlay::RestoreConfirm: draw_restore_confirm(); break;
            case ui::Overlay::Modal: draw_modal(); break;
            case ui::Overlay::None: break;
            }
        }
        g_prev_hits.swap(g_hits);

        SDL_RenderPresent(g.renderer);
        SDL_Delay(1);
    }

    log_printf("exit");
    shutdown_ui(g);
    romfsExit();
    log_close();
    return 0;
}

// Linked with -Wl,--wrap=hidInitializeTouchScreen: SDL's Switch touch driver
// calls hidInitializeTouchScreen() from SDL_Init(VIDEO), and the libounce
// version ends the program (diagAbortWithResult) when the system refuses the
// touch screen. This replacement never aborts, does nothing when touch is off
// in the settings and activates the device at most once.
extern "C" void __wrap_hidInitializeTouchScreen(void) { touch_activate(); }
