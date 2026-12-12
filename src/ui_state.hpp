#pragma once

// Pure UI logic for PokoEdit: list navigation, auto-repeat, search, the
// "what changes" diff, text wrapping, dialog key handling, touch gestures and
// settings. No SDL, no libnx: everything here is exercised by tests/ui_test.cpp
// on the host. main.cpp only draws and maps buttons/touches to these calls.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ui {

// Button bits. Same values as libnx's HidNpadButton_* (main.cpp static_asserts
// it), so a pad mask can be passed straight in.
constexpr uint64_t kA = 1ull << 0;
constexpr uint64_t kB = 1ull << 1;
constexpr uint64_t kX = 1ull << 2;
constexpr uint64_t kY = 1ull << 3;
constexpr uint64_t kStickL = 1ull << 4;
constexpr uint64_t kStickR = 1ull << 5;
constexpr uint64_t kL = 1ull << 6;
constexpr uint64_t kR = 1ull << 7;
constexpr uint64_t kZL = 1ull << 8;
constexpr uint64_t kZR = 1ull << 9;
constexpr uint64_t kPlus = 1ull << 10;
constexpr uint64_t kMinus = 1ull << 11;
constexpr uint64_t kLeft = 1ull << 12;
constexpr uint64_t kUp = 1ull << 13;
constexpr uint64_t kRight = 1ull << 14;
constexpr uint64_t kDown = 1ull << 15;
// Left stick as a d-pad (HidNpadButton_StickLLeft/Up/Right/Down).
constexpr uint64_t kStickLLeft = 1ull << 16;
constexpr uint64_t kStickLUp = 1ull << 17;
constexpr uint64_t kStickLRight = 1ull << 18;
constexpr uint64_t kStickLDown = 1ull << 19;

// Folds the left stick into the d-pad bits, so both move the cursor.
uint64_t fold_stick(uint64_t buttons);

constexpr int kMainSlots = 120;        // inventory: 0..119 main, B1..B10 secondary
constexpr int kInventorySlots = 130;
constexpr int32_t kCoinsMax = 9999999;  // the editor's hard limit

// ------------------------------------------------------------- formatting

// 15700 -> "15.700" (Spanish) / "15,700" (English).
std::string format_thousands(int64_t value);
// "1.5 MB", "820 B"...
std::string format_size(uint64_t bytes);
// 0..119 -> "37", 120..129 -> "B1".."B10".
std::string slot_label(int slot);

// ----------------------------------------------------------- list cursor

struct ListNav {
    int selected = 0;
    int scroll = 0;
};

int clamp_index(int index, int count);  // 0 when count <= 0
// Moves the cursor by delta. wrap: a single step past an end jumps to the
// other end (only used for fresh presses; auto-repeat stops at the ends).
void nav_move(ListNav& nav, int count, int delta, bool wrap);
void nav_home(ListNav& nav);
void nav_end(ListNav& nav, int count);
// Keeps selected in range and visible inside a window of `visible` rows.
void nav_fit(ListNav& nav, int count, int visible);
// Scrolls the window (touch drag) and drags the cursor along if it leaves it.
void nav_scroll(ListNav& nav, int count, int visible, int rows);

// Cycles tabs, skipping unavailable ones. Returns current if none is.
int cycle_tab(int current, int direction, const std::vector<bool>& available);

// ------------------------------------------------------------ auto-repeat

// Held-button auto-repeat. A fresh press fires at once; held, it fires again
// after `delay` ms and then every `rate` ms (every `fast_rate` ms once held
// for `fast_after` ms). Buttons outside `repeat_mask` fire only on press.
class Repeater {
public:
    uint32_t delay = 300;
    uint32_t rate = 75;
    uint32_t fast_after = 1500;
    uint32_t fast_rate = 30;

    // held: buttons currently down. Returns the buttons that act this frame.
    uint64_t update(uint64_t held, uint32_t now_ms, uint64_t repeat_mask);
    // Buttons that were pressed this frame (no repeats).
    uint64_t pressed() const { return pressed_; }
    // How long `button` has been held (0 if it is not).
    uint32_t held_ms(uint64_t button, uint32_t now_ms) const;
    // Forget everything (e.g. after a blocking dialog), so a button still held
    // when the dialog closes does not fire.
    void reset(uint64_t held_now);

private:
    uint64_t prev_ = 0;
    uint64_t pressed_ = 0;
    uint64_t swallow_ = 0;  // held across reset(): ignored until released
    uint32_t start_[64] = {};
    uint32_t next_[64] = {};
};

// Swallows every held button when the screen context changes (browser or
// editor, tab, top overlay...). Call update() with the context key at the
// start of a frame and again after anything that may switch screens within
// the frame (a touch on a tab). A button still held across the change acts
// again only once it is released and pressed anew, so a held R that paged
// the Backups list never adds 10.000 coins on the Monedas tab.
class InputGate {
public:
    // True when key differs from the previous one; then repeater.reset(held).
    bool update(uint64_t key, uint64_t held, Repeater& repeater);

private:
    bool have_ = false;
    uint64_t key_ = 0;
};

// Quantity step while holding Left/Right: 1, then 10 after `after_ms`.
int accel_step(uint32_t held_ms, uint32_t after_ms = 1200);

// ----------------------------------------------------------------- search

// Lower-case + folds Latin accents (á→a, ñ→n, ç→c, ü→u...) for matching.
std::string fold_search(const std::string& text);
// Splits a folded query on spaces/commas.
std::vector<std::string> search_tokens(const std::string& query);
// All tokens must match. "#12" = exact id 12; a number matches an id that
// starts with it or a name that contains it; text matches the folded name.
bool item_matches(const std::string& folded_name, uint16_t id,
                  const std::vector<std::string>& tokens);
// Picker list: ids 1..names.size()-1 (named only if asked), filtered by query
// and ordered: exact id first, then names starting with the query, then by id.
std::vector<uint16_t> filter_items(const std::vector<std::string>& folded_names,
                                   const std::string& query, bool named_only);

struct SlotView {
    uint16_t id = 0;
    uint8_t count = 0;
    bool empty() const { return id == 0; }
};

enum class SlotFilter { All, Occupied, Empty };
// Inventory view: slot indices that match the filter and the query (query
// tokens match the item name/id, or a slot label like "b3" / "37").
std::vector<int> filter_slots(const std::vector<SlotView>& slots,
                              const std::vector<std::string>& folded_names,
                              const std::string& query, SlotFilter filter);

// ------------------------------------------------------------------- diff

struct Snapshot {
    bool loaded = false;
    bool coins_editable = false;
    int32_t coins = 0;
    bool name_valid = true;
    std::string name;
    std::vector<SlotView> slots;
};

struct DiffLine {
    std::string text;
    bool change = true;  // false: informative ("Nombre: sin cambios")
};

struct Diff {
    std::vector<DiffLine> lines;
    int changes = 0;
    bool coins = false;
    bool inventory = false;
    bool name = false;
};

// Readable list of what a save would write, e.g.
//   "Monedas: 15.700 → 99.999", "Ranura 37: — → Oro ×7", "Nombre: sin cambios".
// When a slot changes item, both sides carry the id ("Algas #7 ×3 → Algas
// #1212 ×3"): many ids share a name. newly_collected: items whose collection
// flag goes from 0 to set (0 on saves without flags, e.g. 1.0.4).
// ambiguous (optional): ids whose name is shared with other ids; those always
// carry their id, also next to an empty slot ("— → Algas #7 ×3").
Diff compute_diff(const Snapshot& before, const Snapshot& after,
                  const std::function<std::string(uint16_t)>& item_name,
                  int newly_collected = 0,
                  const std::function<bool(uint16_t)>& ambiguous = nullptr);

// Makes the diff agree with the byte comparison that decides whether save()
// writes (SaveFile::has_changes). No byte change: no change lines, changes =
// 0 (nothing is written, no backup). Bytes changed but no readable line: one
// "Otros datos internos…" change, so the badge, B, the confirmation and the
// writer never disagree.
void reconcile_diff(Diff& diff, bool bytes_changed);

// --------------------------------------------------------- numeric input

enum class NumberParse { Ok, Clamped, Empty, Invalid, TooSmall };
// Digits with optional '.', ' ' or ',' thousand separators. Negative, letters
// or nothing at all are rejected; values above max are clamped.
NumberParse parse_number(const std::string& text, int64_t min, int64_t max, int64_t& out);
int32_t step_coins(int32_t value, int64_t delta);  // clamps to 0..kCoinsMax
// Inventory quantities are edited in 1..kItemMax. A count already above it
// (the save allows up to 255) is kept when stepping up and can be lowered.
constexpr int kItemMax = 99;
int step_quantity(int count, int delta);

// ------------------------------------------------------------ text layout

using Measure = std::function<int(const std::string&)>;

// Largest index <= pos that starts a UTF-8 code point.
size_t utf8_floor(const std::string& text, size_t pos);
// Fits text in max_width, cutting on a code point and adding "…".
// Limits: the result is never wider than max_width (as measured). "…" is
// only added after at least one code point; when even one code point plus
// "…" does not fit, the longest prefix that fits is returned without it
// (possibly ""), never a lone "…".
std::string fit_text(const std::string& text, int max_width, const Measure& measure);
// Word-wraps text (explicit '\n' kept). Long words (paths) break after '/' or
// on a code point; never inside a UTF-8 sequence.
std::vector<std::string> wrap_text(const std::string& text, int max_width,
                                   const Measure& measure);

// --------------------------------------------------------------- overlays

enum class Overlay { None, Picker, Menu, Discard, SaveConfirm, RestoreConfirm, Modal };

struct OverlayFlags {
    bool picker = false;
    bool menu = false;
    bool discard = false;
    bool save_confirm = false;
    bool restore_confirm = false;
    bool modal = false;
};

// The overlay that gets the input (the highest one open).
Overlay top_overlay(const OverlayFlags& flags);

enum class Action {
    None,
    Accept,      // A in a confirmation
    Force,       // X: restore although the version changes
    Cancel,      // B / back
    Save,        // + from the unsaved-changes prompt
    Discard,     // B from the unsaved-changes prompt: leave without saving
    ScrollUp,
    ScrollDown,
    PageUp,
    PageDown,
};

enum class DialogKind { Modal, SaveConfirm, RestoreConfirm, RestoreMismatch, Discard };

// Maps the buttons of one frame to the dialog's action. One action per frame.
Action dialog_action(DialogKind kind, uint64_t buttons);

// Scroll offset of a text box with `total` lines and `visible` rows.
int scroll_clamp(int offset, int total, int visible);

// ------------------------------------------------------------------ menus

struct MenuItem {
    std::string label;
    std::string detail;
    int id = 0;
    bool enabled = true;
};

struct Menu {
    bool active = false;
    int context = 0;  // who opened it (main.cpp enum)
    std::string title;
    std::vector<MenuItem> items;
    ListNav nav;
    uint32_t serial = 0;  // incremented by every menu_open (new screen identity)
};

// Opens a menu with the cursor on the first enabled item.
void menu_open(Menu& menu, int context, const std::string& title, std::vector<MenuItem> items);
enum class MenuResult { None, Chosen, Closed };
// Up/Down move (skipping disabled items), A chooses, B closes. chosen_id is
// set on Chosen.
MenuResult menu_input(Menu& menu, uint64_t buttons, int& chosen_id);

// ------------------------------------------------------------------ touch

struct TouchEvent {
    enum Kind { None, Tap, DoubleTap, Drag } kind = None;
    int x = 0;
    int y = 0;
    int dy = 0;  // Drag: pixels moved since the previous frame (down = +)
};

// One finger: a tap is a touch that ends without moving more than `slop` px;
// two taps within `double_ms` and `double_px` are a double tap (the second
// one is reported as DoubleTap instead of Tap). Moving more than `slop` turns
// the touch into a drag, reported every frame while the finger moves.
class TouchTracker {
public:
    int slop = 18;
    uint32_t double_ms = 450;
    int double_px = 40;

    TouchEvent update(bool touching, int x, int y, uint32_t now_ms);
    // Voids the contact in progress: call it when a confirmation/modal opens
    // or after a blocking call. A finger that is down now (touching_now) gives
    // no Tap/Drag when it lifts; only a touch that starts after every finger
    // was lifted counts. The double-tap memory is kept, so the second tap of
    // a gesture is still reported as DoubleTap (see button_tap_acts).
    void cancel(bool touching_now);
    // True while a voided contact has not been lifted yet.
    bool cancelled() const { return ignore_; }

private:
    bool ignore_ = false;
    bool down_ = false;
    bool dragging_ = false;
    int x0_ = 0, y0_ = 0, x_ = 0, y_ = 0;
    bool have_tap_ = false;
    uint32_t tap_time_ = 0;
    int tap_x_ = 0, tap_y_ = 0;
};

// Converts drag pixels into whole rows, keeping the remainder in accum.
// Dragging the finger up (negative dy) scrolls the list down (positive rows).
int drag_rows(int& accum, int dy, int row_height);

// What a tap landed on: screen context (same key as InputGate), list, row.
struct TapTarget {
    uint64_t screen = 0;
    int list = -1;
    int row = -1;
    bool operator==(const TapTarget& o) const {
        return screen == o.screen && list == o.list && row == o.row;
    }
    bool operator!=(const TapTarget& o) const { return !(*this == o); }
};

// Whether a tap on a list row acts (A) or only selects it. A double tap acts
// only when its first tap hit the same row of the same list on the same
// screen (two quick taps on adjacent rows just select the second one). A
// single tap acts in menus, or on a row that was already selected when
// reselect_acts.
bool row_tap_acts(bool double_tap, const TapTarget& previous, const TapTarget& now,
                  bool already_selected, bool menu_list, bool reselect_acts);

// Whether a tap on a button chip presses it. The second tap of a double tap
// belongs to the gesture that started on the first one: if the screen changed
// in between (the first tap opened a dialog, e.g. "A · restaurar" opening the
// restore confirmation), it never presses the new screen's button. A fresh,
// independent tap is needed to confirm. have_previous: a previous tap exists.
bool button_tap_acts(bool double_tap, bool have_previous, uint64_t previous_screen,
                     uint64_t now_screen);

// --------------------------------------------------------------- settings

struct Settings {
    std::string last_dir;     // last save folder opened (sdmc:/...)
    bool confirm_save = true;  // show the diff before writing
    bool touch = true;         // react to the touch screen
    std::string lang = "en";   // UI language: "en" (default) or "es"
};

std::string settings_serialize(const Settings& settings);
// Unknown keys and invalid values are ignored (defaults kept).
Settings settings_parse(const std::string& text);
// Falls back to path.bak (left by an interrupted replacement) when path is
// missing. A read error (ferror) returns false and leaves settings untouched.
bool settings_load(const std::string& path, Settings& settings);
// Writes path.tmp and renames it over path. If the filesystem refuses to
// rename over an existing file, the valid file is moved to path.bak first and
// only removed once the new one is in place and reads back identical; any
// failure puts path.bak back. The valid configuration is never deleted.
bool settings_save(const std::string& path, const Settings& settings, std::string& error);
// Test hook: replaces std::rename inside settings_save (nullptr restores it).
void settings_set_rename_hook(std::function<int(const char* from, const char* to)> hook);

// --------------------------------------------------------- restore report

// Same meaning as RestoreStatus in backup.hpp (kept separate: no backend
// dependency here). Ok: done and verified; Warning: the folder was replaced
// but its integrity is NOT confirmed; Error: the restore failed.
enum class RestoreLevel { Ok, Warning, Error };

struct RestoreReportInput {
    bool ok = false;        // execute_restore returned true
    RestoreLevel level = RestoreLevel::Error;
    bool changed = false;
    bool full = false;      // ZIP (true) or loose CMNDAT
    bool complete = false;  // ZIP: complete manifest (plan.complete)
    std::string name;       // backup file name
    std::string error;      // !ok
    std::string warning;    // backend note / integrity warning
    std::string previous;   // ZIP: -old folder; CMNDAT: copy of the previous one
    bool reload_failed = false;
    std::string reload_error;
};

struct RestoreReport {
    bool green = false;               // green "Hecho" modal (else red "Aviso")
    bool suggest_delete_old = false;  // text invites deleting the -old folder
    bool success = false;             // status bar as success
    std::string text;                 // modal text
    std::string status;               // status bar line
};

// The modal and status line after a restore. Only a verified, complete ZIP
// restore that reloads invites deleting -old (after checking Pokopia loads);
// a Warning is always red, names -old and asks to keep it, even if the
// CMNDAT loads; a partial ZIP asks to check every zone before deleting -old.
RestoreReport restore_report(const RestoreReportInput& in);

// --------------------------------------------------------- backup details

// Cheap summary of a PokoEdit backup manifest (no ZIP verification).
struct ManifestSummary {
    bool ok = false;
    bool complete = false;
    std::string reason;        // why it is partial ("falta S00/SYDAT.BIN")
    std::string save_version;
    std::string created;
    std::string app;
    int files = 0;
    int dirs = 0;
};
ManifestSummary summarize_manifest(const std::string& text);

}  // namespace ui
