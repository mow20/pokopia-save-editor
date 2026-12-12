// Feature tab: flags (port of PokoHex FlagEditor + FunctionFlags/FunctionFlagInfo).
//
// The save keeps 250 bits in 32 bytes (features::kFunctionFlagsOffset); only
// 1..249 are used: bit index>>3, mask 1<<(index&7). The game stores no names,
// so the labels are the ones PokoHex knows (function_flag_name/is_known in
// game_data); the rest are "función N". Two flags must be read to know whether
// a row changed: the current payload and the one loaded (amber dot).
//
// The list is cached like the inventory view (it is rebuilt only on reset,
// enter, a filter change or a search). The first A of a freshly opened save
// only warns: a flag can unlock story progress or break the game, so it asks
// for a backup ZIP first and needs a second A to actually toggle.

// Short warning: also shown in the tab header (the full text is in the modal).
const char* const kFlagWarning =
    TR_NOOP("Cambiar flags puede romper la partida o desbloquear cosas antes de tiempo. Haz un "
            "backup ZIP con − antes.");

struct FlagView {
    bool valid = false;  // ids matches query/known below
    bool known = true;   // "Conocidos": only the flags with a label (PokoHex list)
    std::string query;
    std::vector<int> ids;  // filtered flag indices, ascending, 1..249
    std::string built_query;
    bool built_known = true;
    int known_total = 0;  // flags with a label, no filter
    ui::ListNav nav;
} g_flags;

bool g_flag_warned = false;  // the warning modal was shown for this save

bool flag_read(const std::vector<uint8_t>& payload, int index, bool& out) {
    return features::function_flag(payload, save_version(), index, out);
}

bool flag_enabled(int index) {
    bool value = false;
    return flag_read(g_editor.save.payload(), index, value) && value;
}

// The flag bit differs from the one the save had when it was opened.
bool flag_changed(int index) {
    bool now = false;
    bool was = false;
    if (!flag_read(g_editor.save.payload(), index, now)) return false;
    if (!flag_read(g_editor.save.original_payload(), index, was)) return false;
    return now != was;
}

int flag_selected() {
    if (g_flags.ids.empty()) return -1;
    return g_flags.ids[ui::clamp_index(g_flags.nav.selected, static_cast<int>(g_flags.ids.size()))];
}

// Rebuilds the filtered list, keeping the selected flag when it is still there.
void flag_rebuild() {
    FlagView& view = g_flags;
    const int keep = flag_selected();
    const std::string query = ui::fold_search(view.query);
    std::string id_query = query;
    if (!id_query.empty() && id_query[0] == '#') id_query.erase(0, 1);
    view.known_total = 0;
    for (int index = 1; index < features::kFunctionFlagCount; ++index)
        if (function_flag_is_known(index)) ++view.known_total;
    view.ids.clear();
    for (int index = 1; index < features::kFunctionFlagCount; ++index) {
        if (view.known && !function_flag_is_known(index)) continue;
        if (!query.empty()) {
            const std::string name = ui::fold_search(function_flag_name(index));
            const std::string number = std::to_string(index);
            const bool match =
                name.find(query) != std::string::npos ||
                (!id_query.empty() && number.find(id_query) != std::string::npos);
            if (!match) continue;
        }
        view.ids.push_back(index);
    }
    view.nav = ui::ListNav{};
    for (size_t i = 0; i < view.ids.size(); ++i)
        if (view.ids[i] == keep) view.nav.selected = static_cast<int>(i);
    view.built_query = view.query;
    view.built_known = view.known;
    view.valid = true;
}

void flag_rebuild_if_needed() {
    if (g_flags.valid && g_flags.built_query == g_flags.query &&
        g_flags.built_known == g_flags.known)
        return;
    flag_rebuild();
}

void flags_reset() {
    g_flags = FlagView{};
    g_flag_warned = false;  // the warning is per opened save
}

void flags_enter() { flag_rebuild_if_needed(); }

void flag_cycle_known() {
    g_flags.known = !g_flags.known;
    g_flags.valid = false;
    flag_rebuild_if_needed();
    set_status(g_flags.known
                   ? trf("Filtro: solo flags con nombre ({0} de {1} conocidos)",
                         {std::to_string(g_flags.ids.size()),
                          std::to_string(g_flags.known_total)})
                   : trf("Filtro: todos los flags ({0} de {1})",
                         {std::to_string(g_flags.ids.size()),
                          std::to_string(features::kFunctionFlagCount - 1)}));
}

void flag_search() {
    std::string query = g_flags.query;
    if (!ask_text(tr("Buscar flag (número o nombre)"), query, query, false, 32, true)) return;
    g_flags.query = query;
    g_flags.valid = false;
    flag_rebuild_if_needed();
    if (query.empty()) {
        set_status(tr("Búsqueda quitada"));
        return;
    }
    set_status(trf("Buscar: «{0}»  ·  {1} de {2} flags",
                   {query, std::to_string(g_flags.ids.size()),
                    std::to_string(features::kFunctionFlagCount - 1)}),
               g_flags.ids.empty() ? Level::Warn : Level::Info);
}

// A: the first toggle of a save only warns (nothing is written); after that
// each A flips the selected flag through the backend, which validates it.
void flag_toggle(int index) {
    bool value = false;
    if (!flag_read(g_editor.save.payload(), index, value)) {
        set_status(tr("No se puede leer este flag en esta versión del save"), Level::Error);
        return;
    }
    if (!g_flag_warned) {
        g_flag_warned = true;
        show_modal(trf("{0} Pulsa A otra vez para cambiarlo.", {tr(kFlagWarning)}), false);
        return;
    }
    std::string error;
    if (!features::set_function_flag(g_editor.save.payload(), save_version(), index, !value,
                                     error)) {
        log_printf("flag %d FAILED: %s", index, error.c_str());
        set_status(trf("Flag #{0}: {1}", {std::to_string(index), error}), Level::Error);
        return;
    }
    g_editor.save.mark_dirty();
    set_status(trf("Flag #{0} ({1}): {2}",
                   {std::to_string(index), function_flag_name(index),
                    value ? tr("desactivado") : tr("activado")}),
               Level::Ok);
}

void flags_draw(int top, int height) {
    if (!feature_tabs_usable()) {
        draw_text(g.fonts.body, 44, top + 16, kWarn,
                  tr("Los flags solo existen en los saves 2.0.1 y 3.0.0."));
        draw_fit(g.fonts.small, 44, top + 56, kWidth - 100, kDim,
                 trf("Este save es {0} y no se puede editar aquí. PokoHex tampoco lo edita.",
                     {save_version_text(save_version())}));
        return;
    }
    flag_rebuild_if_needed();

    // Filter bar (same shape as the inventory one).
    std::string bar;
    SDL_Color bar_color = kDim;
    if (!g_flags.query.empty() || !g_flags.known) {
        bar = tr("Filtro:");
        if (!g_flags.query.empty()) bar += " «" + g_flags.query + "»";
        if (g_flags.known) bar += tr(" solo conocidos");
        bar += trf("  ·  {0} de {1}", {std::to_string(g_flags.ids.size()),
                                       std::to_string(features::kFunctionFlagCount - 1)});
        bar += g_flags.query.empty() ? tr("  ·  Y ve todos") : tr("  ·  B quita la búsqueda");
        bar_color = kCyan;
    } else {
        bar = trf("{0} flags  ·  {1} con nombre  ·  X busca  ·  Y ve todos",
                  {std::to_string(features::kFunctionFlagCount - 1),
                   std::to_string(g_flags.known_total)});
    }
    draw_fit(g.fonts.small, 44, top + 8, kWidth - 100, bar_color, bar);
    draw_fit(g.fonts.small, 44, top + 30, kWidth - 100, kWarn, tr(kFlagWarning));

    const int list_top = top + 58;
    const int visible = std::max(1, (top + height - 4 - list_top) / kRowHeight);
    const int count = static_cast<int>(g_flags.ids.size());
    ui::nav_fit(g_flags.nav, count, visible);
    g_geom[LFeat] = Geom{visible, kRowHeight};
    for (int row = 0; row < visible; ++row) {
        const int index = g_flags.nav.scroll + row;
        if (index >= count) break;
        const int flag = g_flags.ids[index];
        const int y = list_top + row * kRowHeight;
        const bool selected = index == g_flags.nav.selected;
        draw_row_bg(30, y + 1, kWidth - 64, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_text(g.fonts.small, 44, y + 13, kCyan, "#" + std::to_string(flag));
        draw_fit(g.fonts.body, 116, y + 8, kWidth - 260, selected ? kInk : kSoft,
                 function_flag_name(flag));
        const bool on = flag_enabled(flag);
        draw_right(g.fonts.body, kWidth - 76, y + 8, on ? kGood : kOff,
                   on ? tr("Sí") : tr("No"));
        if (flag_changed(flag)) draw_text(g.fonts.small, kWidth - 56, y + 13, kWarn, "•");
        add_hit(30, y + 1, kWidth - 64, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
    draw_list_scrollbar(kWidth - 32, list_top, visible * kRowHeight, count, visible,
                        g_flags.nav.scroll);
    if (count == 0)
        draw_text(g.fonts.body, 44, list_top + 12, kDim,
                  g_flags.query.empty()
                      ? tr("Ningún flag coincide con el filtro. Pulsa Y para ver todos.")
                      : tr("Ningún flag coincide. Pulsa B para quitar la búsqueda."));
}

void flags_hints(std::vector<Hint>& hints) {
    hints.push_back({kA, "A", tr("cambiar")});
    hints.push_back({kX, "X", tr("buscar")});
    hints.push_back({kY, "Y", g_flags.known ? tr("ver todos") : tr("solo conocidos")});
}

void flags_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    (void)now;
    (void)rep;
    if (!feature_tabs_usable()) return;
    flag_rebuild_if_needed();
    if (down & kY) {
        flag_cycle_known();
        return;
    }
    if (down & kX) {
        flag_search();
        return;
    }
    const int count = static_cast<int>(g_flags.ids.size());
    const int page = std::max(1, g_geom[LFeat].visible - 1);
    if (down & (kUp | kDown | kL | kR)) {
        if (down & kUp) ui::nav_move(g_flags.nav, count, -1, pressed & kUp);
        else if (down & kDown) ui::nav_move(g_flags.nav, count, 1, pressed & kDown);
        else if (down & kL) ui::nav_move(g_flags.nav, count, -page, false);
        else ui::nav_move(g_flags.nav, count, page, false);
        return;
    }
    if (down & kA) {
        const int index = flag_selected();
        if (index < 0) set_status(tr("No hay ningún flag seleccionado"), Level::Warn);
        else flag_toggle(index);
    }
}

// B: clears the search and stays in the tab; false lets main.cpp go back.
bool flags_back() {
    if (g_flags.query.empty()) return false;
    g_flags.query.clear();
    g_flags.valid = false;
    flag_rebuild_if_needed();
    set_status(tr("Búsqueda quitada"));
    return true;
}

ui::ListNav* flags_nav(int list, int& count) {
    count = 0;
    if (list != LFeat) return nullptr;
    count = static_cast<int>(g_flags.ids.size());
    return &g_flags.nav;
}

// This tab opens no MenuFeature menu (the modal and the keyboard are overlays).
void flags_menu_choice(int id) {
    (void)id;
    g_menu.active = false;
}
