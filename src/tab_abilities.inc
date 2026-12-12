// Feature tab: player abilities (PokoHex AbilityEditor + PlayerAbilities, Skill
// and Reaction). Three sub-views, switched with Y:
//   Movimientos  the 10 public moves, with their food/dive/absorption unlocks
//   Reacciones   the public reactions (learn one, or all of them)
//   Ruedas       the 8-slot move wheel and the 24-slot reaction wheel
// Rows are drawn as one list (LFeat); the wheel view is a single list with a
// divider between both wheels so touch dragging keeps working.

// ---------------------------------------------------------------- state

enum AbView { kAbMoves = 0, kAbReactions = 1, kAbWheels = 2 };
enum AbMenu { AbMenuNone, AbMenuSkill, AbMenuWheel, AbMenuLearnAll };

int g_ab_view = kAbMoves;
ui::ListNav g_ab_nav_moves;
ui::ListNav g_ab_nav_reactions;
ui::ListNav g_ab_nav_wheels;
AbMenu g_ab_menu = AbMenuNone;
int g_ab_pending = -1;  // move index or wheel row the open menu belongs to
std::vector<bool> g_ab_reaction_public;  // 128, built once from the tables
std::vector<int> g_ab_reactions;         // public reaction ids, ascending

// Moves PokoHex lists (Skill.IsPublic).
constexpr int kAbMoveOrder[] = {1, 2, 3, 4, 5, 6, 10, 11, 12, 13};
constexpr int kAbMoveCount = static_cast<int>(sizeof(kAbMoveOrder) / sizeof(kAbMoveOrder[0]));

// Layout inside PlayerAbilities (features.hpp). The reaction count changes
// between 2.0.1 (128) and 3.0.0 (255), so these are functions, not constants.
size_t kAbSkillWheelOffset() {
    return features::kPlayerAbilitiesOffset + features::kSkillCount * features::kSkillSize;
}
size_t kAbReactionOffset() { return kAbSkillWheelOffset() + features::kSkillWheelCount; }
size_t kAbReactionWheelOffset() {
    return kAbReactionOffset() + features::kReactionCount;
}

// Touch taps on the segmented header. These bits never come from the pad; the
// tab consumes them before anything else (main only reserves +, −, ZL and ZR).
constexpr uint64_t kAbTapView0 = kSubTabTap << 0;  // see subtab_input() in main.cpp
constexpr uint64_t kAbTapView1 = kSubTabTap << 1;
constexpr uint64_t kAbTapView2 = kSubTabTap << 2;

constexpr int kAbRowX = 30;
constexpr int kAbRowW = kWidth - 64;
constexpr int kAbRightText = kWidth - 96;  // right edge of the state text
constexpr int kAbDotX = kWidth - 72;       // amber "changed" dot

ui::ListNav& ab_nav() {
    if (g_ab_view == kAbReactions) return g_ab_nav_reactions;
    if (g_ab_view == kAbWheels) return g_ab_nav_wheels;
    return g_ab_nav_moves;
}

void ab_build_lists() {
    if (g_ab_reaction_public.size() == static_cast<size_t>(features::kReactionCount)) return;
    g_ab_reaction_public.assign(features::kReactionCount, false);
    g_ab_reactions.clear();
    for (int i = 1; i < features::kReactionCount; ++i) {
        if (i > features::kReactionPublicLimit || !reaction_is_public(i)) continue;
        g_ab_reaction_public[static_cast<size_t>(i)] = true;
        g_ab_reactions.push_back(i);
    }
}

std::string ab_move_name(int index) {
    const std::string& name = gd_name(GdTable::Skill, index);
    return name.empty() ? trf("Movimiento {0}", {std::to_string(index)}) : name;
}

std::string ab_reaction_name(int index) {
    const std::string& name = gd_name(GdTable::Reaction, index);
    return name.empty() ? trf("Reacción {0}", {std::to_string(index)}) : name;
}

// True when the bytes [offset, offset + size) differ from the save as loaded.
bool ab_changed(size_t offset, size_t size) {
    const std::vector<uint8_t>& now = g_editor.save.payload();
    const std::vector<uint8_t>& was = g_editor.save.original_payload();
    if (offset > now.size() || size > now.size() - offset) return false;
    if (offset > was.size() || size > was.size() - offset) return false;
    return std::memcmp(now.data() + offset, was.data() + offset, size) != 0;
}

bool ab_move_changed(int index) {
    return ab_changed(features::kPlayerAbilitiesOffset +
                          static_cast<size_t>(index) * features::kSkillSize,
                      features::kSkillSize);
}

// One progress bit inside the 32-byte function-flag block.
bool ab_flag_changed(int byte, uint8_t mask) {
    const std::vector<uint8_t>& now = g_editor.save.payload();
    const std::vector<uint8_t>& was = g_editor.save.original_payload();
    const size_t at = features::kFunctionFlagsOffset + static_cast<size_t>(byte);
    if (at >= now.size() || at >= was.size()) return false;
    return (now[at] & mask) != (was[at] & mask);
}

// Function-flag bits a move row also shows (Surf/Dive/food/absorption/effect),
// taken from features.cpp: unlocking Buceo with Surf learned moves flags only,
// and the amber dot of the row must light up for that too.
bool ab_move_flags_changed(int move) {
    switch (move) {
        case 1: return ab_flag_changed(8, 0x80);                                  // food boost
        case 3: return ab_flag_changed(6, 0x40) || ab_flag_changed(9, 0x02);      // absorption, food
        case 4: return ab_flag_changed(9, 0x04) || ab_flag_changed(15, 0x20);     // food, extra effect
        case 5: return ab_flag_changed(9, 0x01);                                  // food boost
        case 10:
            return ab_flag_changed(7, 0x01) || ab_flag_changed(18, 0x10) ||        // Surf, Dive
                   ab_flag_changed(19, 0x02);                                     // food boost
        case 11: return ab_flag_changed(7, 0x02);                                 // Glide
        default: return false;
    }
}

bool ab_move_marked(int index) { return ab_move_changed(index) || ab_move_flags_changed(index); }

bool ab_reaction_changed(int index) {
    return ab_changed(kAbReactionOffset() + static_cast<size_t>(index), 1);
}

bool ab_skill_wheel_changed(int slot) {
    return ab_changed(kAbSkillWheelOffset() + static_cast<size_t>(slot), 1);
}

bool ab_reaction_wheel_changed(int slot) {
    return ab_changed(kAbReactionWheelOffset() + static_cast<size_t>(slot) * 2, 2);
}

// Wheel slot holding a reaction (0-based, -1 when it is not placed).
int ab_reaction_wheel_slot(const std::vector<uint8_t>& payload, uint32_t version, int index) {
    for (int slot = 0; slot < features::kReactionWheelCount; ++slot) {
        uint8_t id = 0;
        if (!features::reaction_slot(payload, version, slot, id)) return -1;
        if (id == index) return slot;
    }
    return -1;
}

int ab_list_count() {
    if (!feature_tabs_usable()) return 0;
    if (g_ab_view == kAbMoves) return kAbMoveCount;
    if (g_ab_view == kAbReactions) return static_cast<int>(g_ab_reactions.size());
    return features::kSkillWheelCount + features::kReactionWheelCount;
}

// ---------------------------------------------------------------- actions

// Learns (or unlocks) one thing; reports what happened in the status strip.
void ab_do_move_action(int index, int action) {
    std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    const std::string name = ab_move_name(index);
    std::string error;
    if (action == 1) {
        if (features::is_skill_learned(payload, version, index)) {
            set_status(trf("«{0}» ya está aprendido", {name}), Level::Warn);
            return;
        }
        if (!features::learn_skill(payload, version, index, error)) {
            set_status(trf("Error: {0}", {error}), Level::Error);
            log_printf("abilities: learn move %d FAILED: %s", index, error.c_str());
            return;
        }
        g_editor.save.mark_dirty();
        set_status(trf("Movimiento «{0}» aprendido", {name}), Level::Ok);
        log_printf("abilities: learn move %d", index);
        return;
    }
    if (action == 2) {
        if (features::food_boost_unlocked(payload, version, index)) {
            set_status(trf("«{0}» ya tiene la mejora de comida", {name}), Level::Warn);
            return;
        }
        if (!features::unlock_food_boost(payload, version, index, error)) {
            set_status(trf("Error: {0}", {error}), Level::Error);
            log_printf("abilities: food boost %d FAILED: %s", index, error.c_str());
            return;
        }
        g_editor.save.mark_dirty();
        set_status(trf("Mejora de comida desbloqueada: «{0}»", {name}), Level::Ok);
        log_printf("abilities: food boost %d", index);
        return;
    }
    if (action == 3) {
        if (features::dive_unlocked(payload, version)) {
            set_status(tr("Buceo ya está desbloqueado"), Level::Warn);
            return;
        }
        if (!features::unlock_dive(payload, version, error)) {
            set_status(trf("Error: {0}", {error}), Level::Error);
            log_printf("abilities: dive FAILED: %s", error.c_str());
            return;
        }
        g_editor.save.mark_dirty();
        set_status(tr("Buceo desbloqueado"), Level::Ok);
        log_printf("abilities: dive unlocked");
        return;
    }
    if (action == 4) {
        if (features::liquid_absorption_unlocked(payload, version)) {
            set_status(tr("La absorción de líquidos ya está desbloqueada"), Level::Warn);
            return;
        }
        if (!features::unlock_liquid_absorption(payload, version, error)) {
            set_status(trf("Error: {0}", {error}), Level::Error);
            log_printf("abilities: absorption FAILED: %s", error.c_str());
            return;
        }
        g_editor.save.mark_dirty();
        set_status(tr("Absorción de líquidos desbloqueada"), Level::Ok);
        log_printf("abilities: liquid absorption unlocked");
    }
}

void ab_learn_reaction(int index) {
    std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    if (features::reaction_learned(payload, version, index)) {
        set_status(trf("«{0}» ya está aprendida", {ab_reaction_name(index)}), Level::Warn);
        return;
    }
    std::string error;
    if (!features::learn_reaction(payload, version, index, g_ab_reaction_public, error)) {
        set_status(trf("Error: {0}", {error}), Level::Error);
        log_printf("abilities: learn reaction %d FAILED: %s", index, error.c_str());
        return;
    }
    g_editor.save.mark_dirty();
    set_status(trf("Reacción «{0}» aprendida", {ab_reaction_name(index)}), Level::Ok);
    log_printf("abilities: learn reaction %d", index);
}

void ab_learn_all_reactions() {
    std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    int learned = 0;
    std::string first_error;
    for (int index : g_ab_reactions) {
        if (features::reaction_learned(payload, version, index)) continue;
        std::string error;
        if (features::learn_reaction(payload, version, index, g_ab_reaction_public, error))
            ++learned;
        else if (first_error.empty())
            first_error = error;
    }
    if (learned == 0) {
        set_status(first_error.empty() ? tr("Todas las reacciones ya están aprendidas")
                                       : trf("Error: {0}", {first_error}),
                   first_error.empty() ? Level::Warn : Level::Error);
        return;
    }
    std::string message = learned == 1
                              ? tr("1 reacción aprendida")
                              : trf("{0} reacciones aprendidas", {std::to_string(learned)});
    if (!first_error.empty())
        message = trf("{0} (alguna falló: {1})", {message, first_error});
    g_editor.save.mark_dirty();
    set_status(message, first_error.empty() ? Level::Ok : Level::Warn);
    log_printf("abilities: learned %d reactions, first error: %s", learned, first_error.c_str());
}

// slot_row: 0..7 = move wheel, 8..31 = reaction wheel. id: 0 empty, else id+1.
void ab_set_wheel(int slot_row, int id) {
    const bool move = slot_row < features::kSkillWheelCount;
    const int slot = move ? slot_row : slot_row - features::kSkillWheelCount;
    const uint8_t target = id <= 0 ? 0 : static_cast<uint8_t>(id - 1);
    std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    uint8_t current = 0;
    const bool read = move ? features::skill_slot(payload, version, slot, current)
                           : features::reaction_slot(payload, version, slot, current);
    if (!read) {
        set_status(tr("No se pudo leer ese hueco del anillo"), Level::Error);
        return;
    }
    if (current == target) {
        set_status(tr("Ese hueco ya está así"), Level::Warn);
        return;
    }
    std::string error;
    const bool ok =
        move ? features::set_skill_slot(payload, version, slot, target, error)
             : features::set_reaction_slot(payload, version, slot, target, g_ab_reaction_public,
                                           error);
    if (!ok) {
        set_status(trf("Error: {0}", {error}), Level::Error);
        log_printf("abilities: wheel slot %d FAILED: %s", slot, error.c_str());
        return;
    }
    g_editor.save.mark_dirty();
    const std::string name = target == 0 ? tr("vacío")
                            : move ? ab_move_name(target)
                                   : ab_reaction_name(target);
    set_status(move ? trf("Movimiento {0}: {1}", {std::to_string(slot + 1), name})
                    : trf("Reacción {0}: {1}", {std::to_string(slot + 1), name}),
               Level::Ok);
    log_printf("abilities: wheel %s slot %d = %d", move ? "move" : "reaction", slot, target);
}

// ---------------------------------------------------------------- menus

void ab_open_move_menu(int index) {
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    const bool learned = features::is_skill_learned(payload, version, index);
    const std::string name = ab_move_name(index);
    std::vector<ui::MenuItem> items;
    items.push_back(ui::MenuItem{tr("Aprender"), learned ? tr("ya aprendido") : "", 1, !learned});
    if (features::has_food_boost(index)) {
        const bool unlocked = features::food_boost_unlocked(payload, version, index);
        const bool can = features::can_unlock_food_boost(payload, version, index);
        items.push_back(ui::MenuItem{tr("Desbloquear mejora de comida"),
                                     unlocked ? tr("ya desbloqueada")
                                              : can ? "" : tr("aprende el movimiento antes"),
                                     2, can && !unlocked});
    }
    if (index == 10) {
        const bool unlocked = features::dive_unlocked(payload, version);
        items.push_back(ui::MenuItem{tr("Desbloquear Buceo"),
                                     unlocked ? tr("ya desbloqueado")
                                              : learned ? "" : tr("aprende Surf antes"),
                                     3, learned && !unlocked});
    }
    if (index == 3) {
        const bool unlocked = features::liquid_absorption_unlocked(payload, version);
        items.push_back(ui::MenuItem{tr("Desbloquear absorción de líquidos"),
                                     unlocked ? tr("ya desbloqueada") : "", 4,
                                     learned && !unlocked});
    }
    if (std::none_of(items.begin(), items.end(),
                     [](const ui::MenuItem& item) { return item.enabled; })) {
        set_status(trf("«{0}» ya está aprendido y desbloqueado", {name}), Level::Warn);
        return;
    }
    g_ab_menu = AbMenuSkill;
    g_ab_pending = index;
    ui::menu_open(g_menu, MenuFeature, trf("Movimiento: {0}", {name}), items);
}

void ab_open_wheel_menu(int slot_row) {
    const bool move = slot_row < features::kSkillWheelCount;
    const int slot = move ? slot_row : slot_row - features::kSkillWheelCount;
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    uint8_t current = 0;
    const bool read = move ? features::skill_slot(payload, version, slot, current)
                           : features::reaction_slot(payload, version, slot, current);
    if (!read) {
        set_status(tr("No se pudo leer ese hueco del anillo"), Level::Error);
        return;
    }
    std::vector<ui::MenuItem> items;
    items.push_back(ui::MenuItem{tr("Vacío"), current == 0 ? tr("actual") : tr("quitar el hueco"),
                                 0, current != 0});
    if (move) {
        for (int i : kAbMoveOrder) {
            if (!features::skill_can_use_wheel(i) ||
                !features::is_skill_learned(payload, version, i))
                continue;
            items.push_back(ui::MenuItem{ab_move_name(i), i == current ? tr("actual") : "",
                                         i + 1, i != current});
        }
    } else {
        for (int i : g_ab_reactions) {
            if (!features::reaction_learned(payload, version, i)) continue;
            items.push_back(ui::MenuItem{ab_reaction_name(i), i == current ? tr("actual") : "",
                                         i + 1, i != current});
        }
    }
    // The saved slot may hold something that is no longer learned or usable.
    bool listed = current == 0;
    for (const ui::MenuItem& item : items)
        if (item.id == current + 1) listed = true;
    if (!listed)
        items.push_back(ui::MenuItem{move ? ab_move_name(current) : ab_reaction_name(current),
                                     tr("no válido"), current + 1, false});
    if (std::none_of(items.begin(), items.end(),
                     [](const ui::MenuItem& item) { return item.enabled; })) {
        set_status(move ? tr("No hay movimientos aprendidos que puedan ir al anillo")
                        : tr("No hay reacciones aprendidas que puedan ir al anillo"),
                   Level::Warn);
        return;
    }
    g_ab_menu = AbMenuWheel;
    g_ab_pending = slot_row;
    ui::menu_open(g_menu, MenuFeature,
                  move ? trf("Hueco {0} de movimientos", {std::to_string(slot + 1)})
                       : trf("Hueco {0} de reacciones", {std::to_string(slot + 1)}),
                  items);
}

void ab_open_learn_all_menu() {
    int missing = 0;
    {
        const std::vector<uint8_t>& payload = g_editor.save.payload();
        const uint32_t version = save_version();
        for (int index : g_ab_reactions)
            if (!features::reaction_learned(payload, version, index)) ++missing;
    }
    if (missing == 0) {
        set_status(tr("Todas las reacciones ya están aprendidas"), Level::Warn);
        return;
    }
    g_ab_menu = AbMenuLearnAll;
    ui::menu_open(g_menu, MenuFeature, tr("Aprender todas las reacciones"),
                  {ui::MenuItem{missing == 1
                                    ? trf("Sí, aprender {0} reacción", {std::to_string(missing)})
                                    : trf("Sí, aprender {0} reacciones",
                                          {std::to_string(missing)}),
                                tr("ocupan huecos libres del anillo"), 1, true},
                   ui::MenuItem{tr("Cancelar"), "", 2, true}});
}

// ---------------------------------------------------------------- contract

void abilities_reset() {
    g_ab_view = kAbMoves;
    g_ab_nav_moves = ui::ListNav{};
    g_ab_nav_reactions = ui::ListNav{};
    g_ab_nav_wheels = ui::ListNav{};
    g_ab_menu = AbMenuNone;
    g_ab_pending = -1;
    g_ab_reaction_public.clear();
    g_ab_reactions.clear();
}

void abilities_enter() {
    ab_build_lists();
    g_ab_menu = AbMenuNone;
    g_ab_pending = -1;
}

// One segment of the "Movimientos · Reacciones · Ruedas" header.
void ab_segment(int& x, int y, int h, int view, const char* label, uint64_t tap) {
    const int w = text_width(g.fonts.small, label) + 30;
    const bool active = g_ab_view == view;
    fill_rect(x, y, w, h, active ? kDeck : kWell);
    stroke_rect(x, y, w, h, active ? kCyan : kDeck);
    if (active) fill_rect(x, y + h - 3, w, 3, kCyan);
    draw_text(g.fonts.small, x + 15, y + 6, active ? kInk : kDim, label);
    add_hit(x, y, w, h, HitButton, LNone, 0, tap);
    x += w + 10;
}

void ab_draw_moves(int list_top, int visible) {
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    const ui::ListNav& nav = g_ab_nav_moves;
    for (int row = 0; row < visible; ++row) {
        const int index = nav.scroll + row;
        if (index >= kAbMoveCount) break;
        const int move = kAbMoveOrder[index];
        const int y = list_top + row * kRowHeight;
        const bool selected = index == nav.selected;
        const bool learned = features::is_skill_learned(payload, version, move);
        draw_row_bg(kAbRowX, y + 1, kAbRowW, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_fit(g.fonts.body, 60, y + 8, 280, selected ? kInk : kSoft, ab_move_name(move));
        // Unlock badges: green when done, dim when still pending.
        int bx = 350;
        if (features::has_food_boost(move)) {
            const bool on = features::food_boost_unlocked(payload, version, move);
            draw_text(g.fonts.small, bx, y + 13, on ? kGood : kOff, tr("comida"));
            bx += text_width(g.fonts.small, tr("comida")) + 16;
        }
        if (move == 10) {
            const bool on = features::dive_unlocked(payload, version);
            draw_text(g.fonts.small, bx, y + 13, on ? kGood : kOff, tr("buceo"));
            bx += text_width(g.fonts.small, tr("buceo")) + 16;
        }
        if (move == 3) {
            const bool on = features::liquid_absorption_unlocked(payload, version);
            draw_text(g.fonts.small, bx, y + 13, on ? kGood : kOff, tr("absorción"));
            bx += text_width(g.fonts.small, tr("absorción")) + 16;
        }
        if (move == 4) {
            const bool on = features::rock_smash_food_unlocked(payload, version);
            draw_text(g.fonts.small, bx, y + 13, on ? kGood : kOff, tr("efecto extra"));
        }
        draw_right(g.fonts.small, kAbRightText, y + 13, learned ? kGood : kDim,
                   learned ? tr("Aprendido") : tr("No aprendido"));
        if (ab_move_marked(move)) draw_text(g.fonts.small, kAbDotX, y + 13, kWarn, "•");
        add_hit(kAbRowX, y + 1, kAbRowW, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
}

void ab_draw_reactions(int list_top, int visible) {
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    const ui::ListNav& nav = g_ab_nav_reactions;
    for (int row = 0; row < visible; ++row) {
        const int index = nav.scroll + row;
        if (index >= static_cast<int>(g_ab_reactions.size())) break;
        const int reaction = g_ab_reactions[index];
        const int y = list_top + row * kRowHeight;
        const bool selected = index == nav.selected;
        const bool learned = features::reaction_learned(payload, version, reaction);
        draw_row_bg(kAbRowX, y + 1, kAbRowW, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_fit(g.fonts.body, 60, y + 8, 300, selected ? kInk : kSoft,
                 ab_reaction_name(reaction));
        const int slot = ab_reaction_wheel_slot(payload, version, reaction);
        if (slot >= 0)
            draw_text(g.fonts.small, 380, y + 13, kCyan,
                      trf("anillo {0}", {std::to_string(slot + 1)}));
        draw_right(g.fonts.small, kAbRightText, y + 13, learned ? kGood : kDim,
                   learned ? tr("Aprendida") : tr("No aprendida"));
        if (ab_reaction_changed(reaction)) draw_text(g.fonts.small, kAbDotX, y + 13, kWarn, "•");
        add_hit(kAbRowX, y + 1, kAbRowW, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
}

void ab_draw_wheels(int list_top, int visible) {
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    const ui::ListNav& nav = g_ab_nav_wheels;
    const int count = features::kSkillWheelCount + features::kReactionWheelCount;
    for (int row = 0; row < visible; ++row) {
        const int index = nav.scroll + row;
        if (index >= count) break;
        const bool move = index < features::kSkillWheelCount;
        const int slot = move ? index : index - features::kSkillWheelCount;
        const int y = list_top + row * kRowHeight;
        const bool selected = index == nav.selected;
        uint8_t id = 0;
        const bool read = move ? features::skill_slot(payload, version, slot, id)
                               : features::reaction_slot(payload, version, slot, id);
        draw_row_bg(kAbRowX, y + 1, kAbRowW, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        // Divider between the move wheel and the reaction wheel.
        if (index == features::kSkillWheelCount) fill_rect(kAbRowX, y, kAbRowW, 3, kCyan);
        draw_text(g.fonts.small, 60, y + 13, move ? kDim : kSoft,
                  move ? trf("Mov. {0}", {std::to_string(slot + 1)})
                       : trf("Reac. {0}", {std::to_string(slot + 1)}));
        std::string name = tr("— vacío —");
        SDL_Color name_color = kOff;
        if (read && id != 0) {
            name = move ? ab_move_name(id) : ab_reaction_name(id);
            name_color = selected ? kInk : kSoft;
        }
        draw_fit(g.fonts.body, 170, y + 8, 380, name_color, name);
        if (read && id != 0) {
            const bool valid =
                move ? (features::skill_can_use_wheel(id) &&
                        features::is_skill_learned(payload, version, id))
                     : (features::is_reaction_public(id, g_ab_reaction_public) &&
                        features::reaction_learned(payload, version, id));
            if (!valid) draw_text(g.fonts.small, 570, y + 13, kWarn, tr("no disponible"));
        }
        const bool changed = move ? ab_skill_wheel_changed(slot) : ab_reaction_wheel_changed(slot);
        if (changed) draw_text(g.fonts.small, kAbDotX, y + 13, kWarn, "•");
        add_hit(kAbRowX, y + 1, kAbRowW, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
}

void abilities_draw(int top, int height) {
    if (!feature_tabs_usable()) {
        draw_fit(g.fonts.body, 44, top + 20, kWidth - 120, kDim,
                 tr("Habilidades necesita un save 2.0.1 o 3.0.0 y los datos del juego (romfs/data)."));
        return;
    }
    ab_build_lists();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();

    // Segmented header.
    int sx = 44;
    ab_segment(sx, top + 10, 30, kAbMoves, tr("Movimientos"), kAbTapView0);
    ab_segment(sx, top + 10, 30, kAbReactions, tr("Reacciones"), kAbTapView1);
    ab_segment(sx, top + 10, 30, kAbWheels, tr("Ruedas"), kAbTapView2);
    draw_right(g.fonts.small, kWidth - 72, top + 18, kDim,
               trf("{0} cambia de vista", {arrows_lr()}));

    // Summary of the current view.
    std::string summary;
    SDL_Color summary_color = kDim;
    if (g_ab_view == kAbMoves) {
        int learned = 0;
        for (int move : kAbMoveOrder)
            if (features::is_skill_learned(payload, version, move)) ++learned;
        summary = trf("{0} de {1} movimientos aprendidos",
                      {std::to_string(learned), std::to_string(kAbMoveCount)});
        if (learned > 0) summary_color = kSoft;
    } else if (g_ab_view == kAbReactions) {
        int learned = 0;
        for (int reaction : g_ab_reactions)
            if (features::reaction_learned(payload, version, reaction)) ++learned;
        summary = trf("{0} de {1} reacciones aprendidas",
                      {std::to_string(learned), std::to_string(g_ab_reactions.size())});
        if (learned > 0) summary_color = kSoft;
    } else {
        summary = tr("8 huecos de movimientos y 24 de reacciones · A cambia un hueco");
        summary_color = kSoft;
    }
    draw_fit(g.fonts.small, 44, top + 48, kWidth - 120, summary_color, summary);

    const int list_top = top + 74;
    const int visible = std::max(1, (top + height - 4 - list_top) / kRowHeight);
    const int count = ab_list_count();
    ui::ListNav& nav = ab_nav();
    ui::nav_fit(nav, count, visible);
    g_geom[LFeat] = Geom{visible, kRowHeight};
    if (g_ab_view == kAbMoves) ab_draw_moves(list_top, visible);
    else if (g_ab_view == kAbReactions) ab_draw_reactions(list_top, visible);
    else ab_draw_wheels(list_top, visible);
    draw_list_scrollbar(kWidth - 32, list_top, visible * kRowHeight, count, visible, nav.scroll);
    if (count == 0)
        draw_text(g.fonts.body, 44, list_top + 12, kDim,
                  g_ab_view == kAbReactions
                      ? tr("Los datos del juego no traen reacciones públicas.")
                      : tr("Nada que mostrar."));
}

void abilities_hints(std::vector<Hint>& hints) {
    if (!feature_tabs_usable()) return;
    if (g_ab_view == kAbReactions) {
        hints.push_back({kA, "A", tr("aprender")});
        hints.push_back({kX, "X", tr("aprender todas")});
    } else if (g_ab_view == kAbWheels) {
        hints.push_back({kA, "A", tr("cambiar hueco")});
    } else {
        hints.push_back({kA, "A", tr("acciones")});
    }
    hints.push_back({0, arrows_ud(), tr("mover")});
    hints.push_back({0, "L/R", tr("página")});
    hints.push_back({0, arrows_lr(), tr("vista")});
    if (g_ab_view != kAbMoves) hints.push_back({kB, "B", tr("vista movimientos")});
}

void abilities_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    (void)now;
    (void)rep;
    if (!feature_tabs_usable()) return;
    // ←/→, Y or a tap on a segment of the header.
    if (subtab_input(down, pressed, 3, g_ab_view)) return;
    ui::ListNav& nav = ab_nav();
    const int count = ab_list_count();
    const int page = std::max(1, g_geom[LFeat].visible - 1);
    if (down & kUp) {
        ui::nav_move(nav, count, -1, (pressed & kUp) != 0);
        return;
    }
    if (down & kDown) {
        ui::nav_move(nav, count, 1, (pressed & kDown) != 0);
        return;
    }
    if (down & kL) {
        ui::nav_move(nav, count, -page, false);
        return;
    }
    if (down & kR) {
        ui::nav_move(nav, count, page, false);
        return;
    }
    if (count == 0) return;
    const int row = ui::clamp_index(nav.selected, count);
    if (g_ab_view == kAbMoves) {
        if (down & kA) ab_open_move_menu(kAbMoveOrder[row]);
    } else if (g_ab_view == kAbReactions) {
        if (down & kA) ab_learn_reaction(g_ab_reactions[row]);
        else if (down & kX) ab_open_learn_all_menu();
    } else if (down & kA) {
        ab_open_wheel_menu(row);
    }
}

// B goes back to Movimientos from the other sub-views; from there main.cpp
// handles it (leave the editor / discard prompt).
bool abilities_back() {
    if (g_ab_view == kAbMoves) return false;
    g_ab_view = kAbMoves;
    return true;
}

ui::ListNav* abilities_nav(int list, int& count) {
    if (list != LFeat) {
        count = 0;
        return nullptr;
    }
    count = ab_list_count();
    if (count == 0) return nullptr;
    return &ab_nav();
}

void abilities_menu_choice(int id) {
    g_menu.active = false;
    const AbMenu menu = g_ab_menu;
    g_ab_menu = AbMenuNone;
    if (menu == AbMenuSkill) ab_do_move_action(g_ab_pending, id);
    else if (menu == AbMenuWheel) ab_set_wheel(g_ab_pending, id);
    else if (menu == AbMenuLearnAll && id == 1) ab_learn_all_reactions();
}
