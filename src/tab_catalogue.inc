// Feature tab: Catálogo (port of PokoHex CatalogueEditor + CatalogueInfo).
//
// Four sections (Pokédex, Hábitats, Fabricación, Cocina) share one list, one
// search and one bulk action. The backends already implement PokoHex's
// Catalogue and CatalogueInfo: game_data catalogue_entries/catalogue_name (the
// public ids and their names) and features::catalogue_state/can_unlock/
// unlock_one/unlock_all (the save bytes).
//
// Both features::CatalogueType and game_data CatType use the section order
// Pokedex, Habitats, Crafting, Cooking, so static_cast maps one to the other.
// Entries keep the game's ids (1..): Pokedex entry, habitat, recipe row or the
// cooked item id (its variants come from the cooking table). There is no
// "lock" action, same as PokoHex.

constexpr int kCatSections = 4;

// Header counters for the active section.
struct CatCounts {
    int complete = 0;  // state 2
    int partial = 0;   // state 1 (Pokédex/Hábitats only)
    int total = 0;     // public entries of the section
};

struct CatTabState {
    int section = 0;
    std::vector<int> ids[kCatSections];         // public entries, cached once
    bool ids_ready[kCatSections] = {false, false, false, false};
    int selected[kCatSections] = {0, 0, 0, 0};  // last cursor per section
    ui::ListNav nav;                            // cursor over the filtered view
    std::string query;
    std::vector<int> view;  // ids shown for the active section
    bool view_ok = false;
    int view_section = -1;
    std::string view_query;
    int menu = 0;  // 1 = entry menu, 2 = "todo" menu (menu_choice branches on it)
};
CatTabState g_cat;

features::CatalogueType cat_ftype(int section) {
    return static_cast<features::CatalogueType>(section);
}

CatType cat_type(int section) { return static_cast<CatType>(section); }

std::string cat_trim(const std::string& text) {
    size_t first = 0;
    size_t last = text.size();
    while (first < last && (text[first] == ' ' || text[first] == '\t')) ++first;
    while (last > first && (text[last - 1] == ' ' || text[last - 1] == '\t')) --last;
    return text.substr(first, last - first);
}

bool cat_query_active() { return !cat_trim(g_cat.query).empty(); }

std::string cat_entry_name(int id) {
    const std::string name = catalogue_name(cat_type(g_cat.section), id, g.item_names);
    return name.empty() ? trf("Entrada {0}", {std::to_string(id)}) : name;
}

SDL_Color cat_state_color(int state) {
    if (state == 2) return kGood;
    if (state == 1) return kCyan;
    return kDim;
}

// Plural counters of the header ("Registrados 119 · Vistos 38 · de 374").
const char* cat_count_label(int section) {
    static const char* const labels[kCatSections] = {TR_NOOP("Registrados"), TR_NOOP("Construidos"),
                                                     TR_NOOP("Aprendidas"), TR_NOOP("Conocidas")};
    return tr(labels[section]);
}

// nullptr when the section has no partial state (Fabricación, Cocina).
const char* cat_partial_label(int section) {
    static const char* const labels[kCatSections] = {TR_NOOP("Vistos"), TR_NOOP("Descubiertos"),
                                                     nullptr, nullptr};
    return labels[section] ? tr(labels[section]) : nullptr;
}

// The id lists only depend on the game tables and the item name table, which
// are loaded once at startup: build each one once per save (PokoHex does it
// per refresh).
void cat_ensure_ids() {
    for (int section = 0; section < kCatSections; ++section) {
        if (g_cat.ids_ready[section]) continue;
        g_cat.ids[section] = catalogue_entries(cat_type(section), g.item_names);
        g_cat.ids_ready[section] = true;
    }
}

// Filters the active section on the trimmed query: folded case-insensitive
// substring of the name, or the exact id (PokoHex matches name or id too).
void cat_sync_view() {
    if (g_cat.view_ok && g_cat.view_section == g_cat.section && g_cat.view_query == g_cat.query)
        return;
    cat_ensure_ids();
    const std::vector<int>& ids = g_cat.ids[g_cat.section];
    const std::string needle = ui::fold_search(cat_trim(g_cat.query));
    g_cat.view.clear();
    if (needle.empty()) {
        g_cat.view = ids;
    } else {
        for (int id : ids) {
            if (std::to_string(id) == needle ||
                ui::fold_search(catalogue_name(cat_type(g_cat.section), id, g.item_names))
                        .find(needle) != std::string::npos)
                g_cat.view.push_back(id);
        }
    }
    g_cat.view_ok = true;
    g_cat.view_section = g_cat.section;
    g_cat.view_query = g_cat.query;
    // Keep the cursor on the entry selected before (PokoHex Selection[]), or
    // on the first row when it is not listed any more.
    g_cat.nav = ui::ListNav{};
    const int previous = g_cat.selected[g_cat.section];
    if (previous > 0) {
        for (size_t i = 0; i < g_cat.view.size(); ++i)
            if (g_cat.view[i] == previous) {
                g_cat.nav.selected = static_cast<int>(i);
                break;
            }
    }
}

int cat_selected_entry() {
    if (g_cat.view.empty()) return 0;
    return g_cat.view[ui::clamp_index(g_cat.nav.selected, static_cast<int>(g_cat.view.size()))];
}

// Cursor moved: remember the id so switching section/search does not lose it.
void cat_sync_selected() {
    const int id = cat_selected_entry();
    if (id > 0) g_cat.selected[g_cat.section] = id;
}

CatCounts cat_counts() {
    CatCounts counts;
    const features::CatalogueType type = cat_ftype(g_cat.section);
    const std::vector<uint16_t>& cooking = cooking_table();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    for (int id : g_cat.ids[g_cat.section]) {
        const int state = features::catalogue_state(payload, version, type, id, cooking);
        if (state == 2) ++counts.complete;
        else if (state == 1) ++counts.partial;
        ++counts.total;
    }
    return counts;
}

// Public entries of the active section that can still be completed.
int cat_pending_unlock() {
    const features::CatalogueType type = cat_ftype(g_cat.section);
    const std::vector<uint16_t>& cooking = cooking_table();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const uint32_t version = save_version();
    int pending = 0;
    for (int id : g_cat.ids[g_cat.section])
        if (features::catalogue_can_unlock(payload, version, type, id, false, cooking)) ++pending;
    return pending;
}

void cat_apply_one(bool partial) {
    if (!feature_tabs_usable()) return;
    cat_sync_view();
    const int id = cat_selected_entry();
    if (id <= 0) {
        set_status(tr("No hay entradas en esta sección"), Level::Warn);
        return;
    }
    const features::CatalogueType type = cat_ftype(g_cat.section);
    const std::vector<uint16_t>& cooking = cooking_table();
    const uint32_t version = save_version();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    if (!features::catalogue_can_unlock(payload, version, type, id, partial, cooking)) {
        set_status(trf("{0}: nada que cambiar", {cat_entry_name(id)}), Level::Warn);
        return;
    }
    std::string error;
    if (!features::catalogue_unlock_one(g_editor.save.payload(), version, type, id, partial,
                                        cooking, error)) {
        set_status(trf("Catálogo: {0}", {error}), Level::Error);
        return;
    }
    g_editor.save.mark_dirty();
    const int state =
        features::catalogue_state(g_editor.save.payload(), version, type, id, cooking);
    set_status(trf("{0}: {1}",
                   {cat_entry_name(id), catalogue_status(cat_type(g_cat.section), state)}),
               Level::Ok);
}

// Whole section: only the entries that are not complete yet, like UnlockAll.
void cat_apply_all() {
    if (!feature_tabs_usable()) return;
    cat_ensure_ids();
    const int pending = cat_pending_unlock();
    if (pending == 0) {
        set_status(tr("No queda nada por completar en esta sección"), Level::Warn);
        return;
    }
    const features::CatalogueType type = cat_ftype(g_cat.section);
    std::string error;
    if (!features::catalogue_unlock_all(g_editor.save.payload(), save_version(), type,
                                        g_cat.ids[g_cat.section], cooking_table(), error)) {
        set_status(trf("Catálogo: {0}", {error}), Level::Error);
        return;
    }
    g_editor.save.mark_dirty();
    const std::string action = catalogue_action(cat_type(g_cat.section), true);
    set_status(pending == 1 ? trf("{0}: {1} entrada", {action, std::to_string(pending)})
                            : trf("{0}: {1} entradas", {action, std::to_string(pending)}),
               Level::Ok);
}

// A: full unlock, plus the partial one for Pokédex ("Marcar visto") and
// Hábitats ("Marcar descubierto").
void cat_open_entry_menu() {
    cat_sync_view();
    const int id = cat_selected_entry();
    if (id <= 0) {
        set_status(tr("No hay entradas en esta sección"), Level::Warn);
        return;
    }
    const features::CatalogueType type = cat_ftype(g_cat.section);
    const std::vector<uint16_t>& cooking = cooking_table();
    const uint32_t version = save_version();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const int state = features::catalogue_state(payload, version, type, id, cooking);
    std::vector<ui::MenuItem> items;
    items.push_back({catalogue_action(cat_type(g_cat.section)),
                     catalogue_status(cat_type(g_cat.section), state), 1,
                     features::catalogue_can_unlock(payload, version, type, id, false,
                                                    cooking)});
    if (g_cat.section <= 1)
        items.push_back({g_cat.section == 0 ? tr("Marcar visto") : tr("Marcar descubierto"), "", 2,
                         features::catalogue_can_unlock(payload, version, type, id, true,
                                                        cooking)});
    ui::menu_open(g_menu, MenuFeature,
                  trf("{0} · {1}",
                      {catalogue_title(cat_type(g_cat.section)), cat_entry_name(id)}),
                  items);
    g_cat.menu = 1;
}

// X: complete the whole section (with its count and the recipe-order note) or
// search. Acts on the whole section, not on the filtered view, like PokoHex.
void cat_open_all_menu() {
    cat_ensure_ids();
    const int pending = cat_pending_unlock();
    // Recipes take a learned-order counter: the confirmation says where they
    // land (the menu detail column is too narrow for the whole sentence).
    const std::string title = trf(
        "{0} · {1}",
        {catalogue_title(cat_type(g_cat.section)),
         g_cat.section == 2 ? tr("todo (al final del orden aprendido)") : tr("toda la sección")});
    std::vector<ui::MenuItem> items;
    std::string detail = pending == 1 ? trf("{0} pendiente", {std::to_string(pending)})
                                      : trf("{0} pendientes", {std::to_string(pending)});
    if (g_cat.section == 2) detail += tr(" · recetas al final");
    items.push_back({trf("{0} ({1} entradas)",
                         {catalogue_action(cat_type(g_cat.section), true),
                          std::to_string(pending)}),
                     detail, 1, pending > 0});
    items.push_back({tr("Buscar…"), cat_query_active() ? "«" + cat_trim(g_cat.query) + "»" : "", 2,
                     true});
    items.push_back({tr("Cancelar"), "", 3, true});
    ui::menu_open(g_menu, MenuFeature, title, items);
    g_cat.menu = 2;
}

void cat_ask_search() {
    std::string query = cat_trim(g_cat.query);
    if (!ask_text(tr("Buscar en el catálogo (nombre o ID)"), query, query, false, 32, true)) return;
    g_cat.query = cat_trim(query);
    cat_sync_view();
    if (g_cat.query.empty()) {
        set_status(tr("Búsqueda quitada"));
        return;
    }
    set_status(trf("Búsqueda «{0}»: {1} de {2} entradas",
                   {g_cat.query, std::to_string(g_cat.view.size()),
                    std::to_string(g_cat.ids[g_cat.section].size())}),
               Level::Info);
}

void catalogue_reset() { g_cat = CatTabState{}; }

void catalogue_enter() {
    cat_ensure_ids();
    cat_sync_view();
}

void cat_draw_unavailable(int top) {
    draw_text(g.fonts.small, 44, top + 18, kSoft, tr("Catálogo"));
    std::string why;
    if (!g_gamedata_ok)
        why = trf("Faltan los datos del juego (romfs:/data): {0}", {g_gamedata_error});
    else if (!g_editor.save.loaded())
        why = tr("No hay ningún save abierto.");
    else
        why = trf("Este save ({0}) no guarda el catálogo: solo se edita en 2.0.1 o 3.0.0.",
                  {g_editor.save.layout() ? g_editor.save.layout()->label : "?"});
    const std::vector<Line> lines = wrap_lines({Line{why, kWarn}}, g.fonts.small, kWidth - 100);
    int y = top + 48;
    for (const Line& line : lines) {
        draw_text(g.fonts.small, 44, y, line.color, line.text);
        y += TTF_FontLineSkip(g.fonts.small);
    }
}

void catalogue_draw(int top, int height) {
    if (!feature_tabs_usable()) {
        cat_draw_unavailable(top);
        return;
    }
    cat_sync_view();

    // Segmented header: the active section is highlighted (Y cycles).
    int x = 44;
    for (int section = 0; section < kCatSections; ++section) {
        const std::string label = catalogue_title(cat_type(section));
        const int w = text_width(g.fonts.small, label) + 34;
        const bool on = section == g_cat.section;
        fill_rect(x, top + 8, w, 32, on ? kDeck : kDeep);
        if (on) stroke_rect(x, top + 8, w, 32, kCyan);
        draw_text(g.fonts.small, x + (w - text_width(g.fonts.small, label)) / 2, top + 12,
                  on ? kInk : kDim, label);
        add_hit(x, top + 8, w, 32, HitButton, LNone, section, kSubTabTap << section);
        x += w + 8;
    }

    // Counters of the active section.
    const CatCounts counts = cat_counts();
    std::string line = std::string(cat_count_label(g_cat.section)) + " " +
                       std::to_string(counts.complete);
    if (const char* partial = cat_partial_label(g_cat.section))
        line += "  ·  " + std::string(partial) + " " + std::to_string(counts.partial);
    line += trf("  ·  de {0}", {std::to_string(counts.total)});
    draw_fit(g.fonts.small, 44, top + 48, kWidth - 100, kSoft, line);

    // Filter bar, like the inventory one.
    if (cat_query_active())
        draw_fit(g.fonts.small, 44, top + 70, kWidth - 100, kCyan,
                 trf("Búsqueda: «{0}»  ·  {1} de {2}  ·  B la quita",
                     {cat_trim(g_cat.query), std::to_string(g_cat.view.size()),
                      std::to_string(counts.total)}));

    const int list_top = top + (cat_query_active() ? 96 : 76);
    const int visible = std::max(1, (top + height - 4 - list_top) / kRowHeight);
    const int count = static_cast<int>(g_cat.view.size());
    ui::nav_fit(g_cat.nav, count, visible);
    g_geom[LFeat] = Geom{visible, kRowHeight};
    const features::CatalogueType type = cat_ftype(g_cat.section);
    const std::vector<uint16_t>& cooking = cooking_table();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const std::vector<uint8_t>& original = g_editor.save.original_payload();
    const uint32_t version = save_version();
    for (int row = 0; row < visible; ++row) {
        const int index = g_cat.nav.scroll + row;
        if (index >= count) break;
        const int id = g_cat.view[index];
        const int y = list_top + row * kRowHeight;
        const bool selected = index == g_cat.nav.selected;
        draw_row_bg(30, y + 1, kWidth - 64, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_right(g.fonts.small, 118, y + 13, kDim, "#" + std::to_string(id));
        draw_fit(g.fonts.body, 132, y + 8, kWidth - 132 - 330, selected ? kInk : kSoft,
                 cat_entry_name(id));
        const int state = features::catalogue_state(payload, version, type, id, cooking);
        draw_right(g.fonts.small, kWidth - 96, y + 13, cat_state_color(state),
                   catalogue_status(cat_type(g_cat.section), state));
        // Amber dot: this entry differs from what was loaded (same cheap read
        // on original_payload as the tab dot of main.cpp).
        if (state != features::catalogue_state(original, version, type, id, cooking))
            draw_text(g.fonts.small, kWidth - 66, y + 13, kWarn, "•");
        add_hit(30, y + 1, kWidth - 64, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
    draw_list_scrollbar(kWidth - 32, list_top, visible * kRowHeight, count, visible,
                        g_cat.nav.scroll);
    if (count == 0) {
        draw_fit(g.fonts.body, 44, list_top + 12, kWidth - 100, kDim,
                 cat_query_active()
                     ? tr("Ninguna entrada coincide con la búsqueda. Pulsa B para quitarla.")
                     : tr("No hay entradas públicas en esta sección."));
        return;
    }
    cat_sync_selected();
}

void catalogue_hints(std::vector<Hint>& hints) {
    if (!feature_tabs_usable()) return;
    hints.push_back({kA, "A", tr("acción")});
    hints.push_back({kX, "X", tr("todo/buscar")});
    hints.push_back({0, arrows_lr(), tr("sección")});
    if (cat_query_active()) hints.push_back({kB, "B", tr("quitar búsqueda")});
}

void catalogue_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    (void)now;
    (void)rep;
    if (!feature_tabs_usable()) return;
    cat_sync_view();
    // One action per frame, as everywhere else.
    // ←/→, Y or a tap on a segment of the header.
    if (subtab_input(down, pressed, kCatSections, g_cat.section)) {
        cat_sync_view();
        return;
    }
    const int count = static_cast<int>(g_cat.view.size());
    const int page = std::max(1, g_geom[LFeat].visible - 1);
    if (down & (kUp | kDown | kL | kR)) {
        if (down & kUp) ui::nav_move(g_cat.nav, count, -1, pressed & kUp);
        else if (down & kDown) ui::nav_move(g_cat.nav, count, 1, pressed & kDown);
        else if (down & kL) ui::nav_move(g_cat.nav, count, -page, false);
        else ui::nav_move(g_cat.nav, count, page, false);
        cat_sync_selected();
        return;
    }
    if (down & kA) {
        cat_open_entry_menu();
        return;
    }
    if (down & kX) {
        cat_open_all_menu();
        return;
    }
}

bool catalogue_back() {
    if (!cat_query_active()) return false;
    g_cat.query.clear();
    set_status(tr("Búsqueda quitada"));
    return true;
}

ui::ListNav* catalogue_nav(int list, int& count) {
    if (list != LFeat) {
        count = 0;
        return nullptr;
    }
    cat_sync_view();
    count = static_cast<int>(g_cat.view.size());
    return &g_cat.nav;
}

void catalogue_menu_choice(int id) {
    const int menu = g_cat.menu;
    g_cat.menu = 0;
    g_menu.active = false;  // every choice either applies or opens the keyboard
    if (menu == 1) {
        if (id == 1) cat_apply_one(false);
        else if (id == 2) cat_apply_one(true);
    } else if (menu == 2) {
        if (id == 1) cat_apply_all();
        else if (id == 2) cat_ask_search();
    }
}
