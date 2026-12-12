// Host tests for the pure UI logic (src/ui_state.cpp).
// Built and run by tests/run-host-tests.sh.

#include "ui_state.hpp"

#include "i18n.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace ui;

namespace {

int g_failures = 0;

#define CHECK(condition, message)                                           \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                   \
        }                                                                   \
    } while (0)

// 10 px per code point: lets the layout tests reason in characters.
int cp_count(const std::string& text) {
    int n = 0;
    for (unsigned char c : text)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}
const Measure kMeasure = [](const std::string& text) { return cp_count(text) * 10; };

bool valid_utf8_boundaries(const std::string& text) {
    if (text.empty()) return true;
    return (static_cast<unsigned char>(text[0]) & 0xC0) != 0x80;
}

void test_tabs() {
    std::vector<bool> all{true, true, true, true};
    CHECK(cycle_tab(0, 1, all) == 1, "tab next");
    CHECK(cycle_tab(3, 1, all) == 0, "tab wraps forward");
    CHECK(cycle_tab(0, -1, all) == 3, "tab wraps backward");
    std::vector<bool> no_coins{false, true, true, true};
    CHECK(cycle_tab(3, 1, no_coins) == 1, "tab skips unavailable coins");
    CHECK(cycle_tab(1, -1, no_coins) == 3, "tab skips coins backward");
    std::vector<bool> recovery{false, false, false, true};
    CHECK(cycle_tab(3, 1, recovery) == 3, "recovery stays on backups");
    CHECK(cycle_tab(3, -1, recovery) == 3, "recovery stays on backups backward");
    std::vector<bool> none{false, false, false, false};
    CHECK(cycle_tab(2, 1, none) == 2, "no tab available keeps current");
    CHECK(cycle_tab(1, 0, all) == 1, "direction 0 keeps current");
}

void test_nav_empty_and_bounds() {
    ListNav nav;
    nav.selected = 5;
    nav.scroll = 3;
    nav_move(nav, 0, 1, true);
    CHECK(nav.selected == 0 && nav.scroll == 0, "move on empty list resets");
    nav.selected = 7;
    nav_fit(nav, 0, 10);
    CHECK(nav.selected == 0 && nav.scroll == 0, "fit on empty list");
    nav_scroll(nav, 0, 10, 5);
    CHECK(nav.selected == 0 && nav.scroll == 0, "scroll on empty list");
    nav_end(nav, 0);
    CHECK(nav.selected == 0, "end on empty list");
    CHECK(clamp_index(-3, 0) == 0 && clamp_index(9, 5) == 4 && clamp_index(-1, 5) == 0,
          "clamp_index");

    nav = ListNav{};
    nav_move(nav, 5, -1, true);
    CHECK(nav.selected == 4, "wrap from top to bottom on a fresh press");
    nav_move(nav, 5, 1, true);
    CHECK(nav.selected == 0, "wrap from bottom to top");
    nav_move(nav, 5, -1, false);
    CHECK(nav.selected == 0, "auto-repeat stops at the top");
    nav.selected = 4;
    nav_move(nav, 5, 1, false);
    CHECK(nav.selected == 4, "auto-repeat stops at the bottom");
    nav.selected = 1;
    nav_move(nav, 130, 10, true);
    CHECK(nav.selected == 11, "page down");
    nav.selected = 125;
    nav_move(nav, 130, 10, true);
    CHECK(nav.selected == 129, "page down clamps (no wrap)");
    nav_move(nav, 130, -500, true);
    CHECK(nav.selected == 0, "page up clamps");
}

void test_nav_scroll_window() {
    ListNav nav;
    nav.selected = 20;
    nav_fit(nav, 130, 10);
    CHECK(nav.scroll == 11, "fit scrolls so the cursor is the last visible row");
    nav.selected = 5;
    nav_fit(nav, 130, 10);
    CHECK(nav.scroll == 5, "fit scrolls up to the cursor");
    nav.scroll = 200;
    nav.selected = 129;
    nav_fit(nav, 130, 10);
    CHECK(nav.scroll == 120, "scroll never passes the end");
    nav = ListNav{};
    nav_fit(nav, 3, 10);
    CHECK(nav.scroll == 0, "short list does not scroll");

    nav = ListNav{};
    nav_scroll(nav, 130, 10, 15);
    CHECK(nav.scroll == 15 && nav.selected == 15, "drag scroll pulls the cursor down");
    nav.selected = 24;
    nav_scroll(nav, 130, 10, -10);
    CHECK(nav.scroll == 5 && nav.selected == 14, "drag scroll pulls the cursor up");
    nav_scroll(nav, 130, 10, 1000);
    CHECK(nav.scroll == 120 && nav.selected >= 120 && nav.selected <= 129, "drag clamps");
    nav_scroll(nav, 5, 10, 3);
    CHECK(nav.scroll == 0 && nav.selected == 4, "drag on a short list");
}

void test_repeater() {
    Repeater rep;
    rep.delay = 300;
    rep.rate = 100;
    rep.fast_after = 1000;
    rep.fast_rate = 50;
    const uint64_t mask = kUp | kDown;
    CHECK(rep.update(kUp, 0, mask) == kUp, "press fires at once");
    CHECK(rep.pressed() == kUp, "pressed reports the edge");
    CHECK(rep.update(kUp, 16, mask) == 0, "no repeat before the delay");
    CHECK(rep.pressed() == 0, "held is not a new press");
    CHECK(rep.update(kUp, 299, mask) == 0, "still nothing at 299 ms");
    CHECK(rep.update(kUp, 300, mask) == kUp, "first repeat at the delay");
    CHECK(rep.update(kUp, 350, mask) == 0, "no repeat before the rate");
    CHECK(rep.update(kUp, 400, mask) == kUp, "repeat at the rate");
    CHECK(rep.held_ms(kUp, 400) == 400, "held time");
    // Count repeats in the fast phase.
    int fires = 0;
    for (uint32_t t = 1000; t <= 1500; t += 10)
        if (rep.update(kUp, t, mask) & kUp) ++fires;
    CHECK(fires >= 9 && fires <= 12, "fast repeat after fast_after (~every 50 ms)");
    CHECK(rep.update(0, 1510, mask) == 0, "release");
    CHECK(rep.held_ms(kUp, 1510) == 0, "held time after release");

    // Buttons outside the mask fire once.
    CHECK(rep.update(kA, 2000, mask) == kA, "A fires on press");
    CHECK(rep.update(kA, 2400, mask) == 0, "A does not repeat");
    CHECK(rep.update(kA, 3000, mask) == 0, "A still does not repeat");

    // Reset swallows a button still held (keyboard closed with A).
    rep.reset(kA);
    CHECK(rep.update(kA, 3100, mask) == 0, "swallowed A does not fire after reset");
    CHECK(rep.update(kA | kDown, 3110, mask) == kDown, "other buttons still work");
    CHECK(rep.update(kDown, 3120, mask) == 0, "A released");
    CHECK(rep.update(kA | kDown, 3130, mask) == kA, "A fires again after release");

    // Timer wrap-around: ticks near UINT32_MAX.
    Repeater wrap;
    wrap.delay = 300;
    wrap.rate = 100;
    const uint32_t base = 0xFFFFFF00u;
    CHECK(wrap.update(kDown, base, mask) == kDown, "press near wrap");
    CHECK(wrap.update(kDown, base + 100, mask) == 0, "no early repeat near wrap");
    CHECK(wrap.update(kDown, base + 300, mask) == kDown, "repeat across the wrap");

    CHECK(accel_step(0) == 1 && accel_step(1199) == 1 && accel_step(1200) == 10, "accel step");
    CHECK(fold_stick(kStickLUp) & kUp, "stick up folds to d-pad up");
    CHECK(fold_stick(kStickLRight | kA) == (kStickLRight | kA | kRight), "stick right folds");
}

void test_search_fold() {
    CHECK(fold_search("Poción") == "pocion", "fold ó");
    CHECK(fold_search("ÑANDÚ") == "nandu", "fold upper-case Ñ and Ú");
    CHECK(fold_search("Pingüino") == "pinguino", "fold ü");
    CHECK(fold_search("Façade À") == "facade a", "fold ç and À");
    CHECK(fold_search("abc 123") == "abc 123", "ascii unchanged");
    const std::vector<std::string> tokens = search_tokens("  Bola,  POKé ");
    CHECK(tokens.size() == 2 && tokens[0] == "bola" && tokens[1] == "poke", "tokens");
    CHECK(search_tokens("   ").empty(), "blank query has no tokens");
}

void test_filter_items() {
    std::vector<std::string> names(200);
    names[1] = "Poción";
    names[12] = "Madera";
    names[120] = "Poción Máxima";
    names[121] = "Super Poción";
    names[125] = "";  // unnamed
    names[150] = "Tabla de madera";
    std::vector<std::string> folded;
    for (const std::string& n : names) folded.push_back(fold_search(n));

    std::vector<uint16_t> ids = filter_items(folded, "", true);
    CHECK(ids.size() == 5, "empty query lists every named item");
    ids = filter_items(folded, "", false);
    CHECK(ids.size() == 199, "named_only off lists ids 1..199");
    CHECK(ids.front() == 1, "id 0 is never listed");

    ids = filter_items(folded, "pocion", true);
    CHECK(ids.size() == 3, "accent-insensitive search");
    CHECK(ids[0] == 1 && ids[1] == 120 && ids[2] == 121,
          "names starting with the query come first");
    ids = filter_items(folded, "POCIÓN max", true);
    CHECK(ids.size() == 1 && ids[0] == 120, "all tokens must match");
    ids = filter_items(folded, "#12", true);
    CHECK(ids.size() == 1 && ids[0] == 12, "#id is exact");
    ids = filter_items(folded, "#125", true);
    CHECK(ids.empty(), "#id respects named_only");
    ids = filter_items(folded, "#125", false);
    CHECK(ids.size() == 1 && ids[0] == 125, "#id finds unnamed with named_only off");
    ids = filter_items(folded, "12", true);
    CHECK(!ids.empty() && ids[0] == 12, "exact id first for a number");
    CHECK(ids.size() == 3, "number matches id prefix (12, 120, 121; unnamed 125 excluded)");
    ids = filter_items(folded, "madera", true);
    CHECK(ids.size() == 2 && ids[0] == 12 && ids[1] == 150, "prefix match ranks first");
    ids = filter_items(folded, "zzz", true);
    CHECK(ids.empty(), "no results");
    ids = filter_items(folded, "#abc", true);
    CHECK(ids.empty(), "malformed #id matches nothing");
}

void test_filter_slots() {
    std::vector<std::string> names(50);
    names[7] = "Oro";
    names[9] = "Poción";
    std::vector<std::string> folded;
    for (const std::string& n : names) folded.push_back(fold_search(n));
    std::vector<SlotView> slots(kInventorySlots);
    slots[0] = {7, 3};
    slots[37] = {9, 1};
    slots[122] = {7, 10};  // B3

    CHECK(filter_slots(slots, folded, "", SlotFilter::All).size() == 130, "all slots");
    CHECK(filter_slots(slots, folded, "", SlotFilter::Occupied).size() == 3, "occupied");
    CHECK(filter_slots(slots, folded, "", SlotFilter::Empty).size() == 127, "empty");
    std::vector<int> v = filter_slots(slots, folded, "oro", SlotFilter::All);
    CHECK(v.size() == 2 && v[0] == 0 && v[1] == 122, "by name");
    v = filter_slots(slots, folded, "b3", SlotFilter::All);
    CHECK(v.size() == 1 && v[0] == 122, "by secondary slot label");
    v = filter_slots(slots, folded, "37", SlotFilter::All);
    CHECK(v.size() == 1 && v[0] == 37, "by slot number");
    v = filter_slots(slots, folded, "pocion", SlotFilter::Empty);
    CHECK(v.empty(), "query and empty filter");
    std::vector<SlotView> none;
    CHECK(filter_slots(none, folded, "oro", SlotFilter::All).empty(), "no slots loaded");
}

Snapshot sample() {
    Snapshot s;
    s.loaded = true;
    s.coins_editable = true;
    s.coins = 15700;
    s.name = "Ash";
    s.slots.resize(kInventorySlots);
    s.slots[3] = {9, 7};
    return s;
}

std::string names_for(uint16_t id) {
    if (id == 9) return "Oro";
    if (id == 11) return "Poción";
    return "?";
}

void test_diff_review5() {
    // Many ids share a name: when the item changes, both sides show the id.
    auto same_name = [](uint16_t id) {
        return (id == 7 || id == 1212) ? std::string("Algas") : std::string("?");
    };
    Snapshot before = sample();
    before.slots[10] = {7, 3};
    Snapshot after = before;
    after.slots[10] = {1212, 3};
    Diff diff = compute_diff(before, after, same_name);
    bool found = false;
    for (const DiffLine& line : diff.lines)
        found |= line.text == "Ranura 10: Algas #7 ×3 → Algas #1212 ×3";
    CHECK(found && diff.changes == 1, "repeated names show the ids");
    after.slots[10] = {7, 5};
    diff = compute_diff(before, after, same_name);
    found = false;
    for (const DiffLine& line : diff.lines) found |= line.text == "Ranura 10: Algas ×3 → Algas ×5";
    CHECK(found, "same item: quantity change without ids");

    // Edits that end where they started: the writer sees no byte change.
    after = before;
    after.name = "Gary";
    diff = compute_diff(before, after, same_name);
    CHECK(diff.changes == 1 && diff.name, "name edit is a change");
    reconcile_diff(diff, false);
    CHECK(diff.changes == 0 && !diff.name && !diff.coins && !diff.inventory,
          "no byte change: diff 0");
    bool info = false;
    for (const DiffLine& line : diff.lines) {
        CHECK(!line.change, "no change lines left");
        info |= line.text.find("nada que escribir") != std::string::npos;
    }
    CHECK(info, "informative line explains why nothing is written");
    diff = compute_diff(before, before, same_name);
    reconcile_diff(diff, true);
    CHECK(diff.changes == 1 && diff.lines.back().change, "bytes changed: never diff 0");
    diff = compute_diff(before, after, same_name);
    reconcile_diff(diff, true);
    CHECK(diff.changes == 1, "readable change kept as is");
}

void test_input_gate() {
    Repeater rep;
    rep.delay = 300;
    rep.rate = 100;
    InputGate gate;
    const uint64_t mask = kR | kRight;
    CHECK(!gate.update(1, kR, rep), "first key only stored");
    CHECK(rep.update(kR, 0, mask) == kR, "R pages on the Backups screen");
    CHECK(rep.update(kR, 300, mask) == kR, "R repeats while held");
    // A tap switches to the Monedas tab while R is still held.
    CHECK(gate.update(2, kR, rep), "context change detected");
    for (uint32_t t = 316; t < 3000; t += 16)
        CHECK(rep.update(kR, t, mask) == 0, "held R never repeats on the new tab");
    CHECK(rep.update(0, 3000, mask) == 0, "release");
    CHECK(rep.update(kR, 3016, mask) == kR, "a fresh press acts again");
    CHECK(!gate.update(2, kR, rep), "same context: nothing swallowed");
    CHECK(rep.update(kR, 3316, mask) == kR, "repeat works within the same tab");
}

void test_row_taps() {
    const TapTarget row4{7, 1, 4}, row5{7, 1, 5}, other_list{7, 2, 4}, other_screen{8, 1, 4};
    CHECK(!row_tap_acts(true, row4, row5, true, false, true), "double tap on adjacent rows");
    CHECK(!row_tap_acts(true, row4, other_list, true, false, true), "double tap across lists");
    CHECK(!row_tap_acts(true, row4, other_screen, true, false, true), "double tap across screens");
    CHECK(row_tap_acts(true, row4, row4, false, false, false), "double tap on the same row acts");
    CHECK(row_tap_acts(false, row4, row5, false, true, false), "menu rows act on a tap");
    CHECK(!row_tap_acts(false, row4, row5, false, false, true), "first tap only selects");
    CHECK(row_tap_acts(false, row5, row5, true, false, true), "tap on the selected row acts");
    CHECK(!row_tap_acts(false, row5, row5, true, false, false), "unless reselect does not act");
}

void test_diff() {
    Snapshot before = sample();
    Snapshot after = before;
    Diff diff = compute_diff(before, after, names_for);
    CHECK(diff.changes == 0, "no changes");
    CHECK(diff.lines.size() == 3, "three 'sin cambios' lines");
    for (const DiffLine& line : diff.lines) CHECK(!line.change, "info lines are not changes");

    after.coins = 99999;
    after.slots[37] = {9, 7};
    after.slots[3] = {9, 12};
    after.slots[121] = {11, 2};
    diff = compute_diff(before, after, names_for);
    CHECK(diff.changes == 4, "four changes");
    CHECK(diff.coins && diff.inventory && !diff.name, "categories");
    CHECK(diff.lines[0].text == "Monedas: 15.700 → 99.999", "coins line");
    CHECK(diff.lines[1].text == "Ranura 3: Oro ×7 → Oro ×12", "quantity line");
    CHECK(diff.lines[2].text == "Ranura 37: — → Oro ×7", "new item line");
    CHECK(diff.lines[3].text == "Barra B2: — → Poción ×2", "secondary bar line");
    CHECK(diff.lines.back().text == "Nombre: sin cambios" && !diff.lines.back().change,
          "unchanged name");

    after = before;
    after.slots[3] = {};
    after.slots[4] = {77, 1};
    after.name = "Misty";
    diff = compute_diff(before, after, names_for, 2);
    CHECK(diff.changes == 4, "slot cleared + unnamed item + name + collection");
    bool cleared = false, unnamed = false, name = false, coll = false;
    for (const DiffLine& line : diff.lines) {
        if (line.text == "Ranura 3: Oro ×7 → —") cleared = true;
        if (line.text == "Ranura 4: — → Objeto #77 ×1") unnamed = true;
        if (line.text == "Nombre: «Ash» → «Misty»") name = true;
        if (line.text == "Colección: 2 objeto(s) se marcan como obtenidos") coll = true;
    }
    CHECK(cleared && unnamed && name && coll, "diff texts");

    // Empty slots with stale counts are not changes.
    after = before;
    before.slots[5] = {0, 3};
    after.slots[5] = {0, 0};
    CHECK(compute_diff(before, after, names_for).changes == 0, "empty slot count ignored");

    Snapshot unloaded;
    CHECK(compute_diff(unloaded, after, names_for).lines.empty(), "unloaded: no diff");
    Snapshot no_coins = sample();
    no_coins.coins_editable = false;
    CHECK(compute_diff(no_coins, no_coins, names_for).lines.size() == 2, "1.0.4: no coins line");
}

void test_numbers() {
    int64_t v = -1;
    CHECK(parse_number("99999", 0, kCoinsMax, v) == NumberParse::Ok && v == 99999, "plain");
    CHECK(parse_number("99.999", 0, kCoinsMax, v) == NumberParse::Ok && v == 99999,
          "thousand dots");
    CHECK(parse_number(" 1 000 ", 0, kCoinsMax, v) == NumberParse::Ok && v == 1000, "spaces");
    CHECK(parse_number("", 0, kCoinsMax, v) == NumberParse::Empty, "empty");
    CHECK(parse_number("...", 0, kCoinsMax, v) == NumberParse::Empty, "only separators");
    CHECK(parse_number("abc", 0, kCoinsMax, v) == NumberParse::Invalid, "letters");
    CHECK(parse_number("NaN", 0, kCoinsMax, v) == NumberParse::Invalid, "NaN");
    CHECK(parse_number("-5", 0, kCoinsMax, v) == NumberParse::Invalid, "negative");
    CHECK(parse_number("1e9", 0, kCoinsMax, v) == NumberParse::Invalid, "exponent");
    CHECK(parse_number("99999999999999999999999", 0, kCoinsMax, v) == NumberParse::Clamped &&
              v == kCoinsMax,
          "overflow clamps");
    CHECK(parse_number("10000000", 0, kCoinsMax, v) == NumberParse::Clamped && v == kCoinsMax,
          "above max clamps");
    CHECK(parse_number("9999999", 0, kCoinsMax, v) == NumberParse::Ok && v == kCoinsMax, "max");
    CHECK(parse_number("0", 1, 255, v) == NumberParse::TooSmall && v == 1, "below min");
    CHECK(parse_number("256", 1, 255, v) == NumberParse::Clamped && v == 255, "quantity max");
    CHECK(parse_number("12x", 0, 99, v) == NumberParse::Invalid, "trailing garbage");

    CHECK(step_coins(50, -100) == 0, "coins floor");
    CHECK(step_coins(kCoinsMax - 5, 10000) == kCoinsMax, "coins ceiling");
    CHECK(step_coins(1000, 100) == 1100, "coins step");
    CHECK(step_quantity(1, -10) == 1 && step_quantity(95, 10) == 99 && step_quantity(150, 1) == 150 && step_quantity(150, -1) == 149 &&
              step_quantity(5, 1) == 6,
          "quantity steps");

    CHECK(format_thousands(0) == "0", "0");
    CHECK(format_thousands(999) == "999", "999");
    CHECK(format_thousands(1000) == "1.000", "1.000");
    CHECK(format_thousands(15700) == "15.700", "15.700");
    CHECK(format_thousands(9999999) == "9.999.999", "9.999.999");
    CHECK(format_thousands(-1234567) == "-1.234.567", "negative");
    CHECK(format_size(820) == "820 B" && format_size(1536) == "1.5 KB", "format_size");
    CHECK(slot_label(0) == "0" && slot_label(119) == "119" && slot_label(120) == "B1" &&
              slot_label(129) == "B10",
          "slot labels");
}

void test_text_layout() {
    const std::string accents = "ññññññññññ";  // 10 code points, 20 bytes
    CHECK(utf8_floor(accents, 3) == 2, "utf8_floor inside a sequence");
    CHECK(utf8_floor(accents, 100) == accents.size(), "utf8_floor past the end");
    std::string cut = fit_text(accents, 55, kMeasure);
    CHECK(cp_count(cut) * 10 <= 55, "fit_text fits");
    CHECK(cut == "ññññ…", "fit_text cuts on code points and adds an ellipsis");
    CHECK(fit_text("abc", 100, kMeasure) == "abc", "fit_text leaves short text");
    for (int width = 0; width <= 40; ++width) {
        const std::string fitted = fit_text("ñandú", width, kMeasure);
        CHECK(fitted != "…", "fit_text never returns a lone ellipsis");
        CHECK(kMeasure(fitted) <= width, "fit_text never exceeds the width");
        CHECK(valid_utf8_boundaries(fitted), "fit_text keeps UTF-8 whole");
    }
    CHECK(fit_text("ñandú", 10, kMeasure) == "ñ", "one code point without ellipsis");
    CHECK(fit_text("ñandú", 5, kMeasure).empty(), "nothing fits: empty");
    CHECK(fit_text("ñandú", 20, kMeasure) == "ñ…", "two slots: one char and the ellipsis");

    std::vector<std::string> lines = wrap_text("uno dos tres cuatro", 80, kMeasure);
    CHECK(lines.size() == 3 && lines[0] == "uno dos" && lines[1] == "tres" &&
              lines[2] == "cuatro",
          "word wrap");
    for (const std::string& line : lines) CHECK(kMeasure(line) <= 80, "lines fit");

    lines = wrap_text("a\n\nb", 100, kMeasure);
    CHECK(lines.size() == 3 && lines[1].empty(), "explicit newlines and blank lines kept");

    const std::string path = "sdmc:/switch/PokoEdit/backups/save-20261206-101010.zip";
    lines = wrap_text(path, 160, kMeasure);
    CHECK(lines.size() > 1, "long path wraps");
    std::string joined;
    for (const std::string& line : lines) {
        CHECK(kMeasure(line) <= 160, "path pieces fit");
        joined += line;
    }
    CHECK(joined == path, "path wrap loses nothing");
    CHECK(lines[0] == "sdmc:/switch/", "path breaks after '/'");

    lines = wrap_text("ñññññññññññññññññññ", 50, kMeasure);
    for (const std::string& line : lines) {
        CHECK(valid_utf8_boundaries(line), "wrap never splits UTF-8");
        CHECK(kMeasure(line) <= 50, "utf8 pieces fit");
    }
    lines = wrap_text("abc", 0, kMeasure);
    CHECK(!lines.empty() && lines.size() <= 3, "zero width does not loop forever");
}

void test_dialogs() {
    CHECK(top_overlay({}) == Overlay::None, "no overlay");
    OverlayFlags f;
    f.picker = true;
    f.menu = true;
    CHECK(top_overlay(f) == Overlay::Menu, "menu above picker");
    f.discard = true;
    CHECK(top_overlay(f) == Overlay::Discard, "discard above menu");
    f.save_confirm = true;
    CHECK(top_overlay(f) == Overlay::SaveConfirm, "save confirm above discard");
    f.restore_confirm = true;
    CHECK(top_overlay(f) == Overlay::RestoreConfirm, "restore above save");
    f.modal = true;
    CHECK(top_overlay(f) == Overlay::Modal, "modal above everything");

    using K = DialogKind;
    CHECK(dialog_action(K::SaveConfirm, kA) == Action::Accept, "save: A accepts");
    CHECK(dialog_action(K::SaveConfirm, kB) == Action::Cancel, "save: B cancels");
    CHECK(dialog_action(K::SaveConfirm, kA | kB) == Action::Cancel, "save: A+B cancels");
    CHECK(dialog_action(K::SaveConfirm, kPlus) == Action::None, "save: + does nothing");
    CHECK(dialog_action(K::SaveConfirm, kDown) == Action::ScrollDown, "save: scroll");
    CHECK(dialog_action(K::SaveConfirm, kR) == Action::PageDown, "save: page");

    CHECK(dialog_action(K::RestoreConfirm, kA) == Action::Accept, "restore: A");
    CHECK(dialog_action(K::RestoreConfirm, kX) == Action::None, "restore: X does nothing");
    CHECK(dialog_action(K::RestoreMismatch, kA) == Action::Cancel, "mismatch: A cancels");
    CHECK(dialog_action(K::RestoreMismatch, kX) == Action::Force, "mismatch: X forces");
    CHECK(dialog_action(K::RestoreMismatch, kX | kA) == Action::Cancel,
          "mismatch: X+A cancels");
    CHECK(dialog_action(K::RestoreMismatch, kUp) == Action::ScrollUp, "mismatch: scroll");

    CHECK(dialog_action(K::Discard, kA) == Action::Cancel, "discard: A keeps editing");
    CHECK(dialog_action(K::Discard, kPlus) == Action::Save, "discard: + saves");
    CHECK(dialog_action(K::Discard, kB) == Action::Discard, "discard: B leaves");
    CHECK(dialog_action(K::Discard, kA | kB) == Action::Cancel, "discard: A wins over B");
    CHECK(dialog_action(K::Discard, kPlus | kB) == Action::Save, "discard: + wins over B");

    CHECK(dialog_action(K::Modal, kA) == Action::Accept, "modal: A closes");
    CHECK(dialog_action(K::Modal, kB) == Action::Accept, "modal: B closes");
    CHECK(dialog_action(K::Modal, kX) == Action::None, "modal: X does nothing");
    CHECK(dialog_action(K::Modal, kUp) == Action::ScrollUp, "modal: scroll");

    CHECK(scroll_clamp(5, 3, 10) == 0, "short text never scrolls");
    CHECK(scroll_clamp(50, 30, 10) == 20, "scroll stops at the end");
    CHECK(scroll_clamp(-4, 30, 10) == 0, "scroll stops at the top");
}

void test_menu() {
    Menu menu;
    menu_open(menu, 3, "Ranura", {{"Cambiar", "", 1, true},
                                  {"Cantidad", "", 2, false},
                                  {"99", "", 3, false},
                                  {"Vaciar", "", 4, true}});
    CHECK(menu.active && menu.nav.selected == 0, "menu opens on the first item");
    int chosen = 0;
    CHECK(menu_input(menu, kDown, chosen) == MenuResult::None && menu.nav.selected == 3,
          "down skips disabled items");
    CHECK(menu_input(menu, kDown, chosen) == MenuResult::None && menu.nav.selected == 0,
          "down wraps");
    CHECK(menu_input(menu, kUp, chosen) == MenuResult::None && menu.nav.selected == 3,
          "up wraps and skips");
    CHECK(menu_input(menu, kA, chosen) == MenuResult::Chosen && chosen == 4, "A chooses");
    menu.nav.selected = 1;  // touch could land on a disabled row
    chosen = 0;
    CHECK(menu_input(menu, kA, chosen) == MenuResult::None && chosen == 0,
          "A on a disabled item does nothing");
    CHECK(menu_input(menu, kB, chosen) == MenuResult::Closed && !menu.active, "B closes");

    Menu first_disabled;
    menu_open(first_disabled, 1, "x", {{"a", "", 1, false}, {"b", "", 2, true}});
    CHECK(first_disabled.nav.selected == 1, "cursor starts on the first enabled item");
    Menu empty;
    menu_open(empty, 1, "x", {});
    CHECK(menu_input(empty, kA | kDown, chosen) == MenuResult::None, "empty menu is inert");
    // Same context, same row: a reopened menu is still a new screen.
    const uint32_t before = empty.serial;
    menu_open(empty, 1, "x", {});
    CHECK(empty.serial != before, "every menu_open has a new serial");
}

void test_touch() {
    TouchTracker t;
    CHECK(t.update(true, 100, 200, 0).kind == TouchEvent::None, "touch down: nothing yet");
    CHECK(t.update(true, 103, 202, 16).kind == TouchEvent::None, "small wobble: nothing");
    TouchEvent ev = t.update(false, 0, 0, 40);
    CHECK(ev.kind == TouchEvent::Tap && ev.x == 100 && ev.y == 200, "tap at the touch point");

    t.update(true, 110, 205, 200);
    ev = t.update(false, 0, 0, 230);
    CHECK(ev.kind == TouchEvent::DoubleTap, "second tap nearby is a double tap");
    t.update(true, 110, 205, 300);
    ev = t.update(false, 0, 0, 320);
    CHECK(ev.kind == TouchEvent::Tap, "a third tap starts over");

    t.update(true, 110, 205, 1200);  // too late for a double tap
    ev = t.update(false, 0, 0, 1220);
    CHECK(ev.kind == TouchEvent::Tap, "slow second tap is a tap");
    t.update(true, 600, 500, 1300);  // far away
    ev = t.update(false, 0, 0, 1310);
    CHECK(ev.kind == TouchEvent::Tap, "far second tap is a tap");

    TouchTracker d;
    d.update(true, 300, 400, 0);
    ev = d.update(true, 300, 410, 16);
    CHECK(ev.kind == TouchEvent::None, "under the slop: no drag");
    ev = d.update(true, 300, 380, 32);
    CHECK(ev.kind == TouchEvent::Drag && ev.dy == -20, "past the slop: drag from the start");
    ev = d.update(true, 300, 350, 48);
    CHECK(ev.kind == TouchEvent::Drag && ev.dy == -30, "drag reports per-frame movement");
    ev = d.update(true, 300, 350, 64);
    CHECK(ev.kind == TouchEvent::None, "no movement: no event");
    ev = d.update(false, 0, 0, 80);
    CHECK(ev.kind == TouchEvent::None, "releasing a drag is not a tap");
    d.update(true, 300, 350, 100);
    ev = d.update(false, 0, 0, 120);
    CHECK(ev.kind == TouchEvent::Tap, "tap after a drag is not a double tap");

    int accum = 0;
    CHECK(drag_rows(accum, -30, 46) == 0 && accum == 30, "partial row kept");
    CHECK(drag_rows(accum, -30, 46) == 1 && accum == 14, "finger up scrolls down one row");
    CHECK(drag_rows(accum, 100, 46) == -1, "finger down scrolls up");
    CHECK(drag_rows(accum, 10, 0) == 0, "zero row height is ignored");
}

void test_settings() {
    Settings s;
    s.last_dir = "sdmc:/nx2-relink/pokopia/save";
    s.confirm_save = false;
    s.touch = false;
    s.lang = "en";
    const std::string text = settings_serialize(s);
    Settings back = settings_parse(text);
    CHECK(back.last_dir == s.last_dir && !back.confirm_save && !back.touch, "round trip");
    CHECK(back.lang == "en", "the language round-trips");
    CHECK(text.find("idioma=en\n") != std::string::npos, "the language is stored as idioma=");
    CHECK(settings_serialize(Settings{}).find("idioma=en\n") != std::string::npos,
          "the default language is English");

    Settings defaults = settings_parse("");
    CHECK(defaults.last_dir.empty() && defaults.confirm_save && defaults.touch, "defaults");
    CHECK(defaults.lang == "en", "language defaults to English");
    CHECK(settings_parse("idioma=en").lang == "en", "idioma=en parsed");
    CHECK(settings_parse("idioma=es").lang == "es", "idioma=es parsed");
    CHECK(settings_parse("idioma=fr").lang == "en", "an unknown language falls back to English");
    CHECK(settings_parse("idioma=").lang == "en", "an empty language falls back to English");
    Settings odd = settings_parse("# c\r\nlast_dir=C:/x\r\nconfirm_save=maybe\nfoo=bar\ntouch=0\r\n");
    CHECK(odd.last_dir.empty(), "non-sdmc path rejected");
    CHECK(odd.confirm_save, "invalid bool keeps the default");
    CHECK(!odd.touch, "CRLF value parsed");
    CHECK(settings_parse("last_dir=sdmc:/a/../b").last_dir.empty(), "'..' rejected");
    CHECK(settings_parse("last_dir=sdmc:/a/..").last_dir.empty(), "trailing '..' rejected");
    CHECK(settings_parse(std::string("last_dir=sdmc:/a\x01") + "b").last_dir.empty(),
          "control characters rejected");
    CHECK(settings_parse("last_dir=sdmc:/" + std::string(600, 'a')).last_dir.empty(),
          "overlong path rejected");
    CHECK(settings_parse("last_dir=sdmc:/JKSV/Pokopia").last_dir == "sdmc:/JKSV/Pokopia",
          "valid path kept");

    const fs::path dir = fs::temp_directory_path() / "pokoedit-ui-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string path = (dir / "settings.ini").string();
    Settings loaded;
    CHECK(!settings_load(path, loaded), "missing file");
    std::string error;
    CHECK(settings_save(path, s, error), "save");
    CHECK(settings_save(path, s, error), "save over an existing file");
    CHECK(!fs::exists(path + ".tmp"), "no temp left behind");
    CHECK(settings_load(path, loaded) && loaded.last_dir == s.last_dir && !loaded.touch,
          "load what was saved");
    CHECK(!settings_save((dir / "missing" / "settings.ini").string(), s, error) && !error.empty(),
          "unwritable path reports an error");

    // Rename over the file fails, then the final rename fails too: the valid
    // config survives (restored from .bak) and the new one is not half written.
    Settings changed = s;
    changed.last_dir = "sdmc:/otro";
    int calls = 0;
    settings_set_rename_hook([&](const char* from, const char* to) {
        ++calls;
        const std::string f = from;
        if (f.size() > 4 && f.compare(f.size() - 4, 4, ".tmp") == 0) return -1;
        return std::rename(from, to);
    });
    CHECK(!settings_save(path, changed, error) && !error.empty(), "failed rename reported");
    settings_set_rename_hook(nullptr);
    CHECK(calls >= 2, "fallback path exercised");
    CHECK(settings_load(path, loaded) && loaded.last_dir == s.last_dir,
          "valid config kept after a failed rename");
    CHECK(!fs::exists(path + ".tmp") && !fs::exists(path + ".bak"), "no leftovers");

    // Only the first rename fails (FS that cannot rename over a file).
    calls = 0;
    settings_set_rename_hook([&](const char* from, const char* to) {
        if (++calls == 1) return -1;
        return std::rename(from, to);
    });
    CHECK(settings_save(path, changed, error), "fallback rename succeeds");
    settings_set_rename_hook(nullptr);
    CHECK(settings_load(path, loaded) && loaded.last_dir == "sdmc:/otro", "new config in place");
    CHECK(!fs::exists(path + ".bak"), "backup copy removed after success");

    // Moving the old file aside fails: nothing is deleted.
    settings_set_rename_hook([&](const char* from, const char* to) {
        const std::string t = to;
        if (t.size() > 4 && t.compare(t.size() - 4, 4, ".bak") == 0) return -1;
        const std::string f = from;
        if (f.size() > 4 && f.compare(f.size() - 4, 4, ".tmp") == 0 &&
            std::string(to) == path)
            return -1;
        return std::rename(from, to);
    });
    CHECK(!settings_save(path, s, error), "aside failure reported");
    settings_set_rename_hook(nullptr);
    CHECK(settings_load(path, loaded) && loaded.last_dir == "sdmc:/otro",
          "config intact when it cannot be moved aside");

    // A lost main file falls back to settings.ini.bak.
    fs::rename(path, path + ".bak");
    CHECK(settings_load(path, loaded) && loaded.last_dir == "sdmc:/otro", "load from .bak");
    fs::remove_all(dir);
}

void test_manifest_summary() {
    ManifestSummary m = summarize_manifest(
        "PokoEdit backup\nformat: 2\napp: PokoEdit 0.3.0\ncreated: 2026-12-06 10:00:00\n"
        "save_version: 2.0.1 (0x0200017D)\ncomplete: yes\ndir: G00/\ndir: S00/\n"
        "file: 10 0000abcd G00/CMNDAT.BIN\nfile: 5 00001234 S00/SYDAT.BIN\n");
    CHECK(m.ok && m.complete && m.files == 2 && m.dirs == 2, "complete manifest");
    CHECK(m.save_version == "2.0.1 (0x0200017D)" && m.app == "PokoEdit 0.3.0" &&
              m.created == "2026-12-06 10:00:00",
          "manifest fields");
    m = summarize_manifest("PokoEdit backup\r\ncomplete: no (falta S00/SYDAT.BIN)\r\n");
    CHECK(m.ok && !m.complete && m.reason == "falta S00/SYDAT.BIN", "partial manifest");
    CHECK(!summarize_manifest("hello\ncomplete: yes\n").ok, "unknown header");
    CHECK(!summarize_manifest("").ok, "empty manifest");
}

// ------------------------------------------------------ review 6 fixes

// "A · restaurar" tapped twice quickly: the first tap opens the confirmation,
// the second one (a double tap) must not confirm it. A fresh tap does.
void test_double_tap_confirm() {
    TouchTracker touch;
    const uint64_t backups_screen = 0x31, confirm_screen = 0x51;
    // Tap 1 on the chip of the Backups screen.
    CHECK(touch.update(true, 300, 690, 1000).kind == TouchEvent::None, "tap 1 down");
    TouchEvent ev = touch.update(false, 0, 0, 1060);
    CHECK(ev.kind == TouchEvent::Tap, "tap 1 is a tap");
    CHECK(button_tap_acts(false, false, 0, backups_screen), "tap 1 opens the confirmation");
    // Tap 2, same place, 200 ms later: now the confirmation is on screen.
    touch.update(true, 302, 691, 1260);
    ev = touch.update(false, 0, 0, 1300);
    CHECK(ev.kind == TouchEvent::DoubleTap, "tap 2 is the second tap of a double tap");
    CHECK(!button_tap_acts(true, true, backups_screen, confirm_screen),
          "tap 2 does not confirm the new dialog");
    // Tap 3: a new, independent tap on the confirmation.
    touch.update(true, 302, 691, 2000);
    ev = touch.update(false, 0, 0, 2050);
    CHECK(ev.kind == TouchEvent::Tap, "tap 3 is a new tap");
    CHECK(button_tap_acts(false, true, confirm_screen, confirm_screen), "tap 3 confirms");
    // A double tap that stays on one screen still presses (e.g. scrolling chips).
    CHECK(button_tap_acts(true, true, confirm_screen, confirm_screen),
          "double tap on the same screen acts");
    CHECK(!button_tap_acts(true, false, 0, confirm_screen), "double tap without a first tap");
}

void test_diff_ambiguous_ids() {
    auto names = [](uint16_t id) {
        return (id == 7 || id == 1212) ? std::string("Algas") : std::string("Oro");
    };
    auto ambiguous = [](uint16_t id) { return id == 7 || id == 1212; };
    Snapshot before = sample();
    before.slots[10] = {0, 0};
    before.slots[11] = {0, 0};
    Snapshot after = before;
    after.slots[10] = {7, 3};
    after.slots[11] = {9, 2};
    Diff diff = compute_diff(before, after, names, 0, ambiguous);
    bool algas = false, oro = false;
    for (const DiffLine& line : diff.lines) {
        algas |= line.text == "Ranura 10: — → Algas #7 ×3";
        oro |= line.text == "Ranura 11: — → Oro ×2";
    }
    CHECK(algas, "empty -> ambiguous name shows the id");
    CHECK(oro, "empty -> unique name stays without id");
    diff = compute_diff(after, before, names, 0, ambiguous);
    algas = false;
    for (const DiffLine& line : diff.lines) algas |= line.text == "Ranura 10: Algas #7 ×3 → —";
    CHECK(algas, "ambiguous -> empty shows the id");
}

void test_settings_read_error() {
    const fs::path dir = fs::temp_directory_path() / "pokoedit-ui-ferror";
    fs::remove_all(dir);
    fs::create_directories(dir / "settings.ini");  // a folder: fopen works, fread fails
    Settings settings;
    settings.last_dir = "sdmc:/sin-tocar";
    settings.touch = false;
    const bool loaded = settings_load((dir / "settings.ini").string(), settings);
    CHECK(!loaded, "read error reported");
    CHECK(settings.last_dir == "sdmc:/sin-tocar" && !settings.touch, "settings untouched");
    fs::remove_all(dir);
}

void test_manifest_duplicates() {
    const std::string twice =
        "PokoEdit backup\nformat: 2\ncomplete: no (falta S00/SYDAT.BIN)\ncomplete: yes\n";
    CHECK(!summarize_manifest(twice).ok, "two complete lines: manifest refused");
    CHECK(!summarize_manifest("PokoEdit backup\nformat: 2\nformat: 2\n").ok,
          "repeated format refused");
    CHECK(!summarize_manifest("PokoEdit backup\nfile: x 0000abcd G00/A\n").ok,
          "bad inventory line refused");
    CHECK(!summarize_manifest("PokoEdit backup\ncomplete: yes please\n").complete,
          "only the exact 'complete: yes' is complete");
}

// ------------------------------------------------------ review 8 (0.7.0)

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

void test_r8_restore_report() {
    RestoreReportInput in;
    in.ok = true;
    in.changed = true;
    in.full = true;
    in.complete = true;
    in.name = "save-20261206-101010.zip";
    in.previous = "sdmc:/saves/Pokopia-old-20261206-120000";

    // Verified, complete, reloaded: green and the -old may be deleted.
    in.level = RestoreLevel::Ok;
    RestoreReport r = restore_report(in);
    CHECK(r.green && r.success && r.suggest_delete_old && has(r.text, in.previous),
          "report ok: green, suggests deleting -old after Pokopia loads");

    // Final verification failed: red, -old named, never "delete it", even
    // though the CMNDAT loaded (reload OK).
    in.level = RestoreLevel::Warning;
    in.warning = "la carpeta se sustituyó, pero su integridad NO está confirmada (S00/SYDAT.BIN "
                 "(cambiado))";
    r = restore_report(in);
    CHECK(!r.green && !r.success && !r.suggest_delete_old, "report warning: red, no suggestion");
    CHECK(has(r.text, "SIN confirmar") && has(r.text, in.previous) && has(r.text, "NO borres") &&
              !has(r.text, "puedes borrar") && !has(r.text, "Hecho") && has(r.text, in.warning),
          "report warning: text keeps the warning and -old");
    CHECK(has(r.status, "SIN verificar"), "report warning: status line");
    in.reload_failed = true;
    in.reload_error = "x";
    r = restore_report(in);
    CHECK(!r.green && !r.suggest_delete_old && has(r.text, "modo recuperación"),
          "report warning + reload failure");
    in.reload_failed = false;
    in.warning.clear();

    // Verified but the reload failed: not green, no suggestion.
    in.level = RestoreLevel::Ok;
    in.reload_failed = true;
    r = restore_report(in);
    CHECK(!r.green && !r.suggest_delete_old && has(r.text, "modo recuperación"),
          "report ok + reload failure: red");
    in.reload_failed = false;

    // Partial ZIP: zones may be missing; check them before deleting -old.
    in.complete = false;
    r = restore_report(in);
    CHECK(!r.suggest_delete_old && has(r.text, "ZIP parcial") && has(r.text, "zonas") &&
              has(r.text, in.previous) && !has(r.text, "puedes borrar"),
          "report partial: explains zones and -old");

    // Error: red, CMNDAT previous copy named.
    in.ok = false;
    in.level = RestoreLevel::Error;
    in.full = false;
    in.error = "fallo";
    in.previous = "sdmc:/switch/PokoEdit/backups/CMNDAT-x.BIN";
    r = restore_report(in);
    CHECK(!r.green && !r.success && has(r.text, "fallo") && has(r.text, in.previous),
          "report error");
    // No-op: green.
    in.ok = true;
    in.level = RestoreLevel::Ok;
    in.changed = false;
    in.warning = "el save ya coincide con el backup: no se ha escrito nada";
    r = restore_report(in);
    CHECK(r.green && !r.suggest_delete_old, "report no-op");
    // No-op with a warning (e.g. an invalid restored SCSHDAT on a repeat):
    // never green, never a delete suggestion.
    in.level = RestoreLevel::Warning;
    in.warning = "NO borres el journal";
    r = restore_report(in);
    CHECK(!r.green && !r.success && !r.suggest_delete_old && has(r.text, in.warning) &&
              has(r.status, "aviso"),
          "report no-op warning: not green");
}

// A finger resting on the screen when a confirmation opens must not confirm
// it when lifted; a new touch is required.
void test_r8_touch_before_dialog() {
    TouchTracker touch;
    const uint64_t backups_screen = 0x31, confirm_screen = 0x51;
    // Finger down on the Backups screen (where the dialog's A chip will be).
    CHECK(touch.update(true, 300, 690, 1000).kind == TouchEvent::None, "pre: finger down");
    // A pressed on the pad opens the confirmation: the screen changes while
    // the finger is still down -> main.cpp cancels the contact.
    touch.cancel(true);
    CHECK(touch.cancelled(), "pre: contact voided");
    // Still down, moving: no drag; lifted: no tap.
    CHECK(touch.update(true, 300, 760, 1100).kind == TouchEvent::None, "pre: no drag");
    CHECK(touch.update(false, 0, 0, 1200).kind == TouchEvent::None,
          "pre: lifting the old finger does not confirm");
    CHECK(!touch.cancelled(), "pre: free once lifted");
    // A new touch on the dialog confirms.
    touch.update(true, 302, 691, 2000);
    TouchEvent ev = touch.update(false, 0, 0, 2050);
    CHECK(ev.kind == TouchEvent::Tap && button_tap_acts(false, true, backups_screen, confirm_screen),
          "pre: a new touch confirms");

    // Back from a blocking validation with a finger already down (the
    // tracker never saw it start): voided too.
    TouchTracker t2;
    t2.cancel(true);
    CHECK(t2.update(true, 300, 690, 5000).kind == TouchEvent::None &&
              t2.update(false, 0, 0, 5050).kind == TouchEvent::None,
          "pre: finger down across a blocking call is ignored");
    t2.update(true, 300, 690, 6000);
    CHECK(t2.update(false, 0, 0, 6050).kind == TouchEvent::Tap, "pre: next touch is new");

    // No finger down: cancel changes nothing, and the double-tap memory stays
    // (the second tap of a gesture is still a DoubleTap, which never presses
    // a new screen's button).
    TouchTracker t3;
    t3.update(true, 300, 690, 7000);
    CHECK(t3.update(false, 0, 0, 7050).kind == TouchEvent::Tap, "pre: tap 1");
    t3.cancel(false);
    CHECK(!t3.cancelled(), "pre: nothing voided without a contact");
    t3.update(true, 301, 690, 7200);
    CHECK(t3.update(false, 0, 0, 7250).kind == TouchEvent::DoubleTap,
          "pre: double tap still detected after cancel");
}

}  // namespace

int main() {
    // The app defaults to English; these cases cover the Spanish UI text.
    i18n_set_lang(Lang::Es);
    test_tabs();
    test_nav_empty_and_bounds();
    test_nav_scroll_window();
    test_repeater();
    test_search_fold();
    test_filter_items();
    test_filter_slots();
    test_diff();
    test_numbers();
    test_text_layout();
    test_dialogs();
    test_menu();
    test_touch();
    test_settings();
    test_manifest_summary();
    test_diff_review5();
    test_input_gate();
    test_row_taps();
    test_double_tap_confirm();
    test_diff_ambiguous_ids();
    test_settings_read_error();
    test_manifest_duplicates();
    test_r8_restore_report();
    test_r8_touch_before_dialog();
    if (g_failures) {
        std::fprintf(stderr, "%d UI check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all UI tests passed\n");
    return 0;
}
