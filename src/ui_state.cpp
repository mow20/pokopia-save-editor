#include "ui_state.hpp"

#include "i18n.hpp"
#include "manifest.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ui {

uint64_t fold_stick(uint64_t buttons) {
    if (buttons & kStickLLeft) buttons |= kLeft;
    if (buttons & kStickLUp) buttons |= kUp;
    if (buttons & kStickLRight) buttons |= kRight;
    if (buttons & kStickLDown) buttons |= kDown;
    return buttons;
}

// ------------------------------------------------------------- formatting

std::string format_thousands(int64_t value) { return i18n_number(value); }

std::string format_size(uint64_t bytes) {
    char text[32];
    if (bytes >= 1024ull * 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.2f GB", bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024ull * 1024)
        std::snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024));
    else if (bytes >= 1024)
        std::snprintf(text, sizeof(text), "%.1f KB", bytes / 1024.0);
    else
        std::snprintf(text, sizeof(text), "%llu B", static_cast<unsigned long long>(bytes));
    return text;
}

std::string slot_label(int slot) {
    if (slot < kMainSlots) return std::to_string(slot);
    return "B" + std::to_string(slot - kMainSlots + 1);
}

// ----------------------------------------------------------- list cursor

int clamp_index(int index, int count) {
    if (count <= 0) return 0;
    return std::max(0, std::min(count - 1, index));
}

void nav_move(ListNav& nav, int count, int delta, bool wrap) {
    if (count <= 0) {
        nav.selected = 0;
        nav.scroll = 0;
        return;
    }
    int target = nav.selected + delta;
    if (wrap && (delta == 1 || delta == -1)) {
        if (target < 0) target = count - 1;
        else if (target >= count) target = 0;
    }
    nav.selected = clamp_index(target, count);
}

void nav_home(ListNav& nav) {
    nav.selected = 0;
    nav.scroll = 0;
}

void nav_end(ListNav& nav, int count) { nav.selected = clamp_index(count - 1, count); }

void nav_fit(ListNav& nav, int count, int visible) {
    visible = std::max(1, visible);
    nav.selected = clamp_index(nav.selected, count);
    if (nav.selected < nav.scroll) nav.scroll = nav.selected;
    if (nav.selected >= nav.scroll + visible) nav.scroll = nav.selected - visible + 1;
    const int max_scroll = std::max(0, count - visible);
    nav.scroll = std::max(0, std::min(max_scroll, nav.scroll));
}

void nav_scroll(ListNav& nav, int count, int visible, int rows) {
    visible = std::max(1, visible);
    const int max_scroll = std::max(0, count - visible);
    nav.scroll = std::max(0, std::min(max_scroll, nav.scroll + rows));
    if (nav.selected < nav.scroll) nav.selected = nav.scroll;
    if (nav.selected >= nav.scroll + visible) nav.selected = nav.scroll + visible - 1;
    nav.selected = clamp_index(nav.selected, count);
}

int cycle_tab(int current, int direction, const std::vector<bool>& available) {
    const int n = static_cast<int>(available.size());
    if (n == 0 || direction == 0) return current;
    for (int step = 1; step <= n; ++step) {
        const int t = ((current + direction * step) % n + n) % n;
        if (available[t]) return t;
    }
    return current;
}

// ------------------------------------------------------------ auto-repeat

namespace {
int bit_index(uint64_t bit) {
    int i = 0;
    while (i < 64 && !(bit & (1ull << i))) ++i;
    return i;
}
}  // namespace

uint64_t Repeater::update(uint64_t held, uint32_t now_ms, uint64_t repeat_mask) {
    swallow_ &= held;  // released buttons stop being swallowed
    const uint64_t effective = held & ~swallow_;
    pressed_ = effective & ~prev_;
    uint64_t out = pressed_;
    for (int i = 0; i < 64; ++i) {
        const uint64_t bit = 1ull << i;
        if (pressed_ & bit) {
            start_[i] = now_ms;
            next_[i] = now_ms + delay;
        } else if ((effective & prev_ & repeat_mask) & bit) {
            if (static_cast<int32_t>(now_ms - next_[i]) >= 0) {
                out |= bit;
                const uint32_t elapsed = now_ms - start_[i];
                next_[i] = now_ms + (elapsed >= fast_after ? fast_rate : rate);
            }
        }
    }
    prev_ = effective;
    return out;
}

uint32_t Repeater::held_ms(uint64_t button, uint32_t now_ms) const {
    if (!(prev_ & button)) return 0;
    return now_ms - start_[bit_index(button)];
}

void Repeater::reset(uint64_t held_now) {
    swallow_ = held_now;
    prev_ = 0;
    pressed_ = 0;
}

bool InputGate::update(uint64_t key, uint64_t held, Repeater& repeater) {
    const bool changed = have_ && key != key_;
    have_ = true;
    key_ = key;
    if (changed) repeater.reset(held);
    return changed;
}

int accel_step(uint32_t held_ms, uint32_t after_ms) { return held_ms >= after_ms ? 10 : 1; }

// ----------------------------------------------------------------- search

std::string fold_search(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
            continue;
        }
        if (c == 0xC3 && i + 1 < text.size()) {
            const unsigned char d = static_cast<unsigned char>(text[i + 1]);
            char mapped = 0;
            const unsigned char low = d >= 0xA0 ? static_cast<unsigned char>(d - 0x20) : d;
            if (low >= 0x80 && low <= 0x85) mapped = 'a';
            else if (low == 0x87) mapped = 'c';
            else if (low >= 0x88 && low <= 0x8B) mapped = 'e';
            else if (low >= 0x8C && low <= 0x8F) mapped = 'i';
            else if (low == 0x91) mapped = 'n';
            else if (low >= 0x92 && low <= 0x96) mapped = 'o';
            else if (low >= 0x99 && low <= 0x9C) mapped = 'u';
            else if (low == 0x9D || d == 0xBF) mapped = 'y';
            if (mapped) {
                out.push_back(mapped);
                ++i;
                continue;
            }
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::vector<std::string> search_tokens(const std::string& query) {
    std::vector<std::string> tokens;
    std::string current;
    const std::string folded = fold_search(query);
    for (char c : folded) {
        if (c == ' ' || c == ',' || c == '\t') {
            if (!current.empty()) tokens.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) tokens.push_back(current);
    return tokens;
}

namespace {
bool all_digits(const std::string& text, size_t from = 0) {
    if (text.size() <= from) return false;
    for (size_t i = from; i < text.size(); ++i)
        if (text[i] < '0' || text[i] > '9') return false;
    return true;
}

bool token_matches(const std::string& folded_name, uint16_t id, const std::string& token) {
    if (token[0] == '#') {
        if (!all_digits(token, 1) || token.size() > 6) return false;
        return std::atoi(token.c_str() + 1) == id;
    }
    if (all_digits(token)) {
        const std::string id_text = std::to_string(id);
        if (id_text.compare(0, token.size(), token) == 0) return true;
    }
    return folded_name.find(token) != std::string::npos;
}
}  // namespace

bool item_matches(const std::string& folded_name, uint16_t id,
                  const std::vector<std::string>& tokens) {
    for (const std::string& token : tokens)
        if (!token_matches(folded_name, id, token)) return false;
    return true;
}

std::vector<uint16_t> filter_items(const std::vector<std::string>& folded_names,
                                   const std::string& query, bool named_only) {
    std::vector<uint16_t> ids;
    const std::vector<std::string> tokens = search_tokens(query);
    const size_t n = std::min<size_t>(folded_names.size(), 0x10000);
    for (size_t i = 1; i < n; ++i) {
        const uint16_t id = static_cast<uint16_t>(i);
        if (named_only && folded_names[i].empty()) continue;
        if (!tokens.empty() && !item_matches(folded_names[i], id, tokens)) continue;
        ids.push_back(id);
    }
    if (tokens.empty()) return ids;
    const std::string& first = tokens[0];
    int exact = -1;
    if (tokens.size() == 1) {
        if (first[0] == '#' && all_digits(first, 1) && first.size() <= 6)
            exact = std::atoi(first.c_str() + 1);
        else if (all_digits(first) && first.size() <= 5)
            exact = std::atoi(first.c_str());
    }
    auto rank = [&](uint16_t id) {
        if (static_cast<int>(id) == exact) return 0;
        if (folded_names[id].compare(0, first.size(), first) == 0) return 1;
        return 2;
    };
    std::stable_sort(ids.begin(), ids.end(),
                     [&](uint16_t a, uint16_t b) { return rank(a) < rank(b); });
    return ids;
}

std::vector<int> filter_slots(const std::vector<SlotView>& slots,
                              const std::vector<std::string>& folded_names,
                              const std::string& query, SlotFilter filter) {
    std::vector<int> out;
    const std::vector<std::string> tokens = search_tokens(query);
    static const std::string kNoName;
    for (int i = 0; i < static_cast<int>(slots.size()); ++i) {
        const SlotView& slot = slots[i];
        if (filter == SlotFilter::Occupied && slot.empty()) continue;
        if (filter == SlotFilter::Empty && !slot.empty()) continue;
        if (!tokens.empty()) {
            const std::string label = fold_search(slot_label(i));
            const std::string& name =
                slot.id < folded_names.size() ? folded_names[slot.id] : kNoName;
            bool all = true;
            for (const std::string& token : tokens) {
                const bool by_item = !slot.empty() && token_matches(name, slot.id, token);
                if (!by_item && token != label) {
                    all = false;
                    break;
                }
            }
            if (!all) continue;
        }
        out.push_back(i);
    }
    return out;
}

// ------------------------------------------------------------------- diff

namespace {
std::string describe_slot(const SlotView& slot,
                          const std::function<std::string(uint16_t)>& item_name, bool with_id,
                          const std::function<bool(uint16_t)>& ambiguous) {
    if (slot.empty()) return "—";
    std::string name = item_name ? item_name(slot.id) : std::string();
    if (name.empty() || name == "?") name = trf("Objeto #{0}", {std::to_string(slot.id)});
    else if (with_id || (ambiguous && ambiguous(slot.id))) name += " #" + std::to_string(slot.id);
    return name + " ×" + std::to_string(slot.count);
}
}  // namespace

Diff compute_diff(const Snapshot& before, const Snapshot& after,
                  const std::function<std::string(uint16_t)>& item_name, int newly_collected,
                  const std::function<bool(uint16_t)>& ambiguous) {
    Diff diff;
    if (!before.loaded || !after.loaded) return diff;
    if (before.coins_editable && after.coins_editable) {
        if (before.coins != after.coins) {
            diff.lines.push_back(
                {trf("Monedas: {0} → {1}",
                     {format_thousands(before.coins), format_thousands(after.coins)}),
                 true});
            diff.coins = true;
            ++diff.changes;
        } else {
            diff.lines.push_back({tr("Monedas: sin cambios"), false});
        }
    }
    const size_t n = std::min(before.slots.size(), after.slots.size());
    int slot_changes = 0;
    for (size_t i = 0; i < n; ++i) {
        const SlotView& a = before.slots[i];
        const SlotView& b = after.slots[i];
        if (a.id == b.id && (a.empty() || a.count == b.count)) continue;
        // An item swapped for another: many ids share a name, show both.
        const bool identity = !a.empty() && !b.empty() && a.id != b.id;
        const std::string slot = slot_label(static_cast<int>(i));
        const std::string left = describe_slot(a, item_name, identity, ambiguous);
        const std::string right = describe_slot(b, item_name, identity, ambiguous);
        if (static_cast<int>(i) < kMainSlots)
            diff.lines.push_back({trf("Ranura {0}: {1} → {2}", {slot, left, right}), true});
        else
            diff.lines.push_back({trf("Barra {0}: {1} → {2}", {slot, left, right}), true});
        ++slot_changes;
    }
    if (slot_changes) {
        diff.inventory = true;
        diff.changes += slot_changes;
    } else {
        diff.lines.push_back({tr("Inventario: sin cambios"), false});
    }
    if (before.name != after.name) {
        diff.lines.push_back({trf("Nombre: «{0}» → «{1}»", {before.name, after.name}), true});
        diff.name = true;
        ++diff.changes;
    } else {
        diff.lines.push_back({tr("Nombre: sin cambios"), false});
    }
    if (newly_collected > 0) {
        diff.lines.push_back(
            {trf("Colección: {0} objeto(s) se marcan como obtenidos",
                 {std::to_string(newly_collected)}),
             true});
        ++diff.changes;
    }
    return diff;
}

void reconcile_diff(Diff& diff, bool bytes_changed) {
    if (!bytes_changed) {
        if (diff.changes == 0) return;
        diff.lines.erase(std::remove_if(diff.lines.begin(), diff.lines.end(),
                                        [](const DiffLine& line) { return line.change; }),
                         diff.lines.end());
        diff.lines.push_back(
            {tr("Los valores editados vuelven a ser los del save: nada que escribir"), false});
        diff.changes = 0;
        diff.coins = diff.inventory = diff.name = false;
        return;
    }
    if (diff.changes > 0) return;
    diff.lines.push_back({tr("Otros datos internos del save cambiaron (se escribirán)"), true});
    diff.changes = 1;
}

// --------------------------------------------------------- numeric input

NumberParse parse_number(const std::string& text, int64_t min, int64_t max, int64_t& out) {
    int64_t value = 0;
    bool digits = false, clamped = false;
    for (char c : text) {
        if (c == '.' || c == ' ' || c == ',' || c == '\'') continue;
        if (c < '0' || c > '9') return NumberParse::Invalid;
        digits = true;
        if (!clamped) {
            value = value * 10 + (c - '0');
            if (value > max) clamped = true;
        }
    }
    if (!digits) return NumberParse::Empty;
    if (clamped) {
        out = max;
        return NumberParse::Clamped;
    }
    if (value < min) {
        out = min;
        return NumberParse::TooSmall;
    }
    out = value;
    return NumberParse::Ok;
}

int32_t step_coins(int32_t value, int64_t delta) {
    int64_t next = static_cast<int64_t>(value) + delta;
    if (next < 0) next = 0;
    if (next > kCoinsMax) next = kCoinsMax;
    return static_cast<int32_t>(next);
}

int step_quantity(int count, int delta) {
    if (delta > 0) return count >= kItemMax ? count : std::min(kItemMax, count + delta);
    return std::max(1, count + delta);
}

// ------------------------------------------------------------ text layout

size_t utf8_floor(const std::string& text, size_t pos) {
    if (pos >= text.size()) return text.size();
    while (pos > 0 && (static_cast<unsigned char>(text[pos]) & 0xC0) == 0x80) --pos;
    return pos;
}

namespace {
// Byte length of the first code point (at least 1).
size_t first_cp_len(const std::string& text) {
    if (text.empty()) return 0;
    size_t len = 1;
    while (len < text.size() && (static_cast<unsigned char>(text[len]) & 0xC0) == 0x80) ++len;
    return len;
}

// Largest code-point-aligned prefix length whose measure(prefix + suffix) fits.
size_t fit_prefix(const std::string& text, int max_width, const Measure& measure,
                  const std::string& suffix) {
    std::vector<size_t> cuts{0};  // every code point boundary
    for (size_t i = 0; i < text.size();) {
        i += first_cp_len(text.substr(i, 4));
        cuts.push_back(std::min(i, text.size()));
    }
    int lo = 0, hi = static_cast<int>(cuts.size()) - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (measure(text.substr(0, cuts[mid]) + suffix) <= max_width) lo = mid;
        else hi = mid - 1;
    }
    return cuts[lo];
}
}  // namespace

std::string fit_text(const std::string& text, int max_width, const Measure& measure) {
    if (measure(text) <= max_width) return text;
    static const std::string kEllipsis = "…";
    const size_t cut = fit_prefix(text, max_width, measure, kEllipsis);
    if (cut > 0) return text.substr(0, cut) + kEllipsis;
    // Not even one code point fits next to "…": the longest prefix that fits
    // on its own (maybe empty), never a lone "…" and never wider than allowed.
    return text.substr(0, fit_prefix(text, max_width, measure, std::string()));
}

std::vector<std::string> wrap_text(const std::string& text, int max_width,
                                   const Measure& measure) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        size_t end = text.find('\n', start);
        const std::string paragraph =
            text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        std::string line;
        const size_t first_line = lines.size();
        size_t pos = 0;
        while (pos <= paragraph.size()) {
            size_t space = paragraph.find(' ', pos);
            if (space == std::string::npos) space = paragraph.size();
            std::string word = paragraph.substr(pos, space - pos);
            pos = space + 1;
            if (word.empty() && space < paragraph.size()) continue;
            const std::string candidate = line.empty() ? word : line + " " + word;
            if (measure(candidate) <= max_width) {
                line = candidate;
            } else {
                if (!line.empty()) lines.push_back(line);
                line.clear();
                while (!word.empty() && measure(word) > max_width) {
                    size_t cut = fit_prefix(word, max_width, measure, "");
                    const size_t slash = word.rfind('/', cut ? cut - 1 : 0);
                    if (cut && slash != std::string::npos && slash > 0 && slash + 1 < cut)
                        cut = slash + 1;
                    if (cut == 0) cut = first_cp_len(word);  // never loop forever
                    lines.push_back(word.substr(0, cut));
                    word = word.substr(cut);
                }
                line = word;
            }
            if (space >= paragraph.size()) break;
        }
        // A blank paragraph keeps its empty line; a word broken to the last
        // byte does not add one.
        if (!line.empty() || lines.size() == first_line) lines.push_back(line);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return lines;
}

// --------------------------------------------------------------- overlays

Overlay top_overlay(const OverlayFlags& f) {
    if (f.modal) return Overlay::Modal;
    if (f.restore_confirm) return Overlay::RestoreConfirm;
    if (f.save_confirm) return Overlay::SaveConfirm;
    if (f.discard) return Overlay::Discard;
    if (f.menu) return Overlay::Menu;
    if (f.picker) return Overlay::Picker;
    return Overlay::None;
}

namespace {
Action scroll_action(uint64_t b) {
    if (b & kUp) return Action::ScrollUp;
    if (b & kDown) return Action::ScrollDown;
    if (b & kL) return Action::PageUp;
    if (b & kR) return Action::PageDown;
    return Action::None;
}
}  // namespace

Action dialog_action(DialogKind kind, uint64_t b) {
    switch (kind) {
    case DialogKind::Modal:
        if (b & (kA | kB | kPlus | kMinus)) return Action::Accept;
        return scroll_action(b);
    case DialogKind::SaveConfirm:
    case DialogKind::RestoreConfirm:
        if (b & kB) return Action::Cancel;  // B wins: never write by accident
        if (b & kA) return Action::Accept;
        return scroll_action(b);
    case DialogKind::RestoreMismatch:
        // A different save version needs X, so a reflex A cannot downgrade.
        if (b & (kA | kB)) return Action::Cancel;
        if (b & kX) return Action::Force;
        return scroll_action(b);
    case DialogKind::Discard:
        if (b & kA) return Action::Cancel;  // keep editing is the safe default
        if (b & kPlus) return Action::Save;
        if (b & kB) return Action::Discard;
        return Action::None;
    }
    return Action::None;
}

int scroll_clamp(int offset, int total, int visible) {
    return std::max(0, std::min(offset, total - std::max(1, visible)));
}

// ------------------------------------------------------------------ menus

void menu_open(Menu& menu, int context, const std::string& title, std::vector<MenuItem> items) {
    menu.active = true;
    menu.serial++;
    menu.context = context;
    menu.title = title;
    menu.items = std::move(items);
    menu.nav = ListNav{};
    for (size_t i = 0; i < menu.items.size(); ++i)
        if (menu.items[i].enabled) {
            menu.nav.selected = static_cast<int>(i);
            break;
        }
}

MenuResult menu_input(Menu& menu, uint64_t b, int& chosen_id) {
    const int count = static_cast<int>(menu.items.size());
    if (b & kB) {
        menu.active = false;
        return MenuResult::Closed;
    }
    if (count == 0) return MenuResult::None;
    if (b & kA) {
        const MenuItem& item = menu.items[clamp_index(menu.nav.selected, count)];
        if (!item.enabled) return MenuResult::None;
        chosen_id = item.id;
        return MenuResult::Chosen;
    }
    const int dir = (b & kUp) ? -1 : (b & kDown) ? 1 : 0;
    if (dir) {
        int index = menu.nav.selected;
        for (int step = 0; step < count; ++step) {
            index = ((index + dir) % count + count) % count;
            if (menu.items[index].enabled) break;
        }
        menu.nav.selected = index;
    }
    return MenuResult::None;
}

// ------------------------------------------------------------------ touch

void TouchTracker::cancel(bool touching_now) {
    if (down_ || touching_now) ignore_ = true;
    down_ = false;
    dragging_ = false;
}

TouchEvent TouchTracker::update(bool touching, int x, int y, uint32_t now_ms) {
    TouchEvent ev;
    if (ignore_) {
        // A voided contact: nothing until every finger is lifted.
        if (!touching) ignore_ = false;
        return ev;
    }
    if (touching) {
        if (!down_) {
            down_ = true;
            dragging_ = false;
            x0_ = x_ = x;
            y0_ = y_ = y;
            return ev;
        }
        int dy = y - y_;
        x_ = x;
        y_ = y;
        if (!dragging_ && (std::abs(x - x0_) > slop || std::abs(y - y0_) > slop)) {
            dragging_ = true;
            dy = y - y0_;
        }
        if (dragging_ && dy != 0) {
            ev.kind = TouchEvent::Drag;
            ev.x = x;
            ev.y = y;
            ev.dy = dy;
        }
        return ev;
    }
    if (!down_) return ev;
    down_ = false;
    if (dragging_) {
        have_tap_ = false;
        return ev;
    }
    ev.x = x0_;
    ev.y = y0_;
    if (have_tap_ && now_ms - tap_time_ <= double_ms && std::abs(x0_ - tap_x_) <= double_px &&
        std::abs(y0_ - tap_y_) <= double_px) {
        ev.kind = TouchEvent::DoubleTap;
        have_tap_ = false;
    } else {
        ev.kind = TouchEvent::Tap;
        have_tap_ = true;
        tap_time_ = now_ms;
        tap_x_ = x0_;
        tap_y_ = y0_;
    }
    return ev;
}

bool row_tap_acts(bool double_tap, const TapTarget& previous, const TapTarget& now,
                  bool already_selected, bool menu_list, bool reselect_acts) {
    if (double_tap) return previous == now;
    if (menu_list) return true;
    return already_selected && reselect_acts;
}

bool button_tap_acts(bool double_tap, bool have_previous, uint64_t previous_screen,
                     uint64_t now_screen) {
    if (!double_tap) return true;
    return have_previous && previous_screen == now_screen;
}

int drag_rows(int& accum, int dy, int row_height) {
    if (row_height <= 0) return 0;
    accum -= dy;
    const int rows = accum / row_height;
    accum -= rows * row_height;
    return rows;
}

// --------------------------------------------------------------- settings

std::string settings_serialize(const Settings& s) {
    std::string text = "# PokoEdit settings (sin datos personales)\n";
    text += "last_dir=" + s.last_dir + "\n";
    text += std::string("confirm_save=") + (s.confirm_save ? "1" : "0") + "\n";
    text += std::string("touch=") + (s.touch ? "1" : "0") + "\n";
    text += std::string("idioma=") + (s.lang == "en" ? "en" : "es") + "\n";
    return text;
}

namespace {
bool parse_bool(const std::string& value, bool& out) {
    if (value == "1" || value == "true" || value == "yes") {
        out = true;
        return true;
    }
    if (value == "0" || value == "false" || value == "no") {
        out = false;
        return true;
    }
    return false;
}

bool valid_dir(const std::string& value) {
    if (value.size() < 6 || value.size() > 512) return false;
    if (value.compare(0, 6, "sdmc:/") != 0) return false;
    if (value.find("/../") != std::string::npos ||
        (value.size() >= 3 && value.compare(value.size() - 3, 3, "/..") == 0))
        return false;
    for (char c : value)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return false;
    return true;
}
}  // namespace

Settings settings_parse(const std::string& text) {
    Settings s;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "last_dir") {
            if (valid_dir(value)) s.last_dir = value;
        } else if (key == "confirm_save") {
            parse_bool(value, s.confirm_save);
        } else if (key == "touch") {
            parse_bool(value, s.touch);
        } else if (key == "idioma") {
            // Unknown languages fall back to Spanish (the default).
            if (value == "es" || value == "en") s.lang = value;
        }
    }
    return s;
}

namespace {
std::function<int(const char*, const char*)> g_rename_hook;

int do_rename(const char* from, const char* to) {
    return g_rename_hook ? g_rename_hook(from, to) : std::rename(from, to);
}

bool read_all(const std::string& path, std::string& text) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    text.clear();
    char buffer[1024];
    size_t got;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 65536)
        text.append(buffer, got);
    const bool ok = std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}
}  // namespace

void settings_set_rename_hook(std::function<int(const char* from, const char* to)> hook) {
    g_rename_hook = std::move(hook);
}

bool settings_load(const std::string& path, Settings& settings) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) file = std::fopen((path + ".bak").c_str(), "rb");
    if (!file) return false;
    std::string text;
    char buffer[1024];
    size_t got;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 16384)
        text.append(buffer, got);
    // A read error leaves the defaults: half a file could carry a cut path.
    const bool read_error = std::ferror(file) != 0;
    std::fclose(file);
    if (read_error) return false;
    settings = settings_parse(text);
    return true;
}

bool settings_save(const std::string& path, const Settings& settings, std::string& error) {
    const std::string tmp = path + ".tmp";
    const std::string text = settings_serialize(settings);
    FILE* file = std::fopen(tmp.c_str(), "wb");
    if (!file) {
        error = trf("no se puede crear {0}", {tmp});
        return false;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    const bool flushed = std::fflush(file) == 0;
    const bool closed = std::fclose(file) == 0;
    if (!written || !flushed || !closed) {
        std::remove(tmp.c_str());
        error = trf("error al escribir {0}", {tmp});
        return false;
    }
    if (do_rename(tmp.c_str(), path.c_str()) == 0) return true;
    // Some filesystems refuse to rename over an existing file. The valid file
    // is moved aside (never deleted) until the new one is in place and reads
    // back identical.
    const std::string bak = path + ".bak";
    std::FILE* probe = std::fopen(path.c_str(), "rb");
    const bool had_file = probe != nullptr;
    if (probe) std::fclose(probe);
    if (had_file) {
        std::remove(bak.c_str());  // a stale copy from an older attempt
        if (do_rename(path.c_str(), bak.c_str()) != 0) {
            std::remove(tmp.c_str());
            error = trf("no se puede renombrar {0} (los ajustes anteriores siguen intactos)",
                        {tmp});
            return false;
        }
    }
    std::string back;
    if (do_rename(tmp.c_str(), path.c_str()) != 0 || !read_all(path, back) || back != text) {
        std::remove(tmp.c_str());
        if (had_file) {
            std::remove(path.c_str());
            do_rename(bak.c_str(), path.c_str());
        }
        error = tr("no se pudieron reemplazar los ajustes (se conservan los anteriores)");
        return false;
    }
    if (had_file) std::remove(bak.c_str());
    return true;
}

// --------------------------------------------------------- backup details

RestoreReport restore_report(const RestoreReportInput& in) {
    RestoreReport r;
    if (!in.ok || in.level == RestoreLevel::Error) {
        r.text = trf("No se pudo restaurar {0}:\n{1}", {in.name, in.error});
        if (!in.full && !in.previous.empty())
            r.text += trf("\nCopia previa del CMNDAT.BIN: {0}", {in.previous});
        r.status = tr("Restauración fallida");
        return r;
    }
    if (!in.changed) {
        if (in.level == RestoreLevel::Warning && !in.warning.empty()) {
            r.text = trf("Sin cambios: {0} ya coincide con el save.\nAviso: {1}",
                         {in.name, in.warning});
            r.status = tr("Sin cambios; aviso pendiente");
            return r;
        }
        r.text = trf("Nada que restaurar: {0}.", {in.warning});
        r.green = r.success = true;
        r.status = trf("El save ya coincide con {0}", {in.name});
        return r;
    }
    if (in.level == RestoreLevel::Warning) {
        // Never green, never "you may delete -old", whatever the reload says.
        r.text = trf("Carpeta sustituida, integridad SIN confirmar ({0}).\n{1}",
                     {in.name, in.warning});
        if (!in.previous.empty())
            r.text += trf("\nEl save anterior está en:\n{0}\nNO borres esa carpeta: revisa el "
                          "save desde el PC antes de usarlo.",
                          {in.previous});
        if (in.reload_failed)
            r.text += trf("\nNo se pudo cargar el save restaurado: {0}\nEdición bloqueada "
                          "(modo recuperación).",
                          {in.reload_error});
        r.status = tr("Restaurado SIN verificar: conserva la carpeta -old");
        return r;
    }
    r.text = trf("Restaurado {0}.", {in.name});
    if (in.full && in.complete) {
        r.text += trf("\nEl save anterior está en:\n{0}\nNo se ha borrado nada.", {in.previous});
        if (!in.reload_failed) {
            r.text += tr(" Cuando compruebes que Pokopia carga la partida, puedes borrar esa "
                         "carpeta a mano.");
            r.suggest_delete_old = true;
        }
    } else if (in.full) {
        r.text += trf("\nZIP parcial: la carpeta del save solo contiene lo que traía el ZIP y "
                      "puede faltar alguna zona. Lo anterior está entero en:\n{0}\nComprueba en "
                      "Pokopia que están todas tus zonas antes de borrar esa carpeta.",
                      {in.previous});
    } else if (!in.previous.empty()) {
        r.text += trf("\nCopia del CMNDAT.BIN anterior: {0}", {in.previous});
    }
    if (!in.warning.empty()) r.text += trf("\nAviso: {0}", {in.warning});
    if (in.reload_failed) {
        r.text += trf("\nNo se pudo cargar el save restaurado: {0}\nEdición bloqueada "
                      "(modo recuperación).",
                      {in.reload_error});
        r.status = tr("Restaurado, pero en modo recuperación");
        return r;
    }
    r.green = r.success = true;
    r.status = tr("Backup restaurado y recargado");
    return r;
}

ManifestSummary summarize_manifest(const std::string& text) {
    // Same parser as the restore backend: a manifest the backend refuses
    // (repeated control field, bad inventory line) is never shown as valid.
    ManifestSummary m;
    ManifestData data;
    std::string error;
    if (!manifest_parse(text, data, error)) return m;
    m.ok = true;
    m.complete = data.complete;
    m.reason = data.reason;
    m.save_version = data.save_version;
    m.created = data.created;
    m.app = data.app;
    m.files = static_cast<int>(data.files.size());
    m.dirs = static_cast<int>(data.dirs.size());
    return m;
}

}  // namespace ui
