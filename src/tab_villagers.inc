// Feature tab: villagers (port of PokoHex VillagerEditor). List of the
// residents with friendship and name-conversation edits, a detail panel and
// an area/search filter. The list is cached: villager_ids() scans 1050
// records, so it is rebuilt only on reset, enter or a filter change.

constexpr int kVillagerListW = 720;

// Sort key of a resident: folded name first, then id (PokoHex order).
struct VillagerSortRow {
    std::string name;
    int index = 0;
    bool operator<(const VillagerSortRow& other) const {
        return name != other.name ? name < other.name : index < other.index;
    }
};

struct VillagerView {
    bool valid = false;  // ids matches query/area
    std::string built_query;
    int built_area = -1;
    std::vector<int> ids;        // filtered, sorted resident indices
    std::vector<int> areas{-1};  // -1 = all zones, then distinct stage ids
    std::vector<std::string> area_labels{TR_NOOP("Todas las zonas")};
    int area = 0;    // index into areas
    std::string query;
    int total = 0;   // non-empty residents, no filter
    ui::ListNav nav;
} g_villagers;

int g_villager_menu_index = -1;  // resident whose menu is open

// The 374-byte record of a resident differs from the one loaded.
bool villager_changed(int index) {
    return region_changed(static_cast<size_t>(index) * features::kVillagerSize,
                          features::kVillagerSize);
}

int villager_selected() {
    if (g_villagers.ids.empty()) return -1;
    return g_villagers.ids[ui::clamp_index(g_villagers.nav.selected,
                                           static_cast<int>(g_villagers.ids.size()))];
}

// Friendships above the 170 tier are kept: the editor may always go back to
// the value the save had when it was opened (like PokoHex).
int villager_max_friendship(int index) {
    features::Villager before;
    if (!features::villager(g_editor.save.original_payload(), save_version(), index, before))
        return features::kFriendshipTierMaximum;
    return std::max<int>(features::kFriendshipTierMaximum, before.friendship);
}

bool villager_filter_active() {
    const int area = ui::clamp_index(g_villagers.area, static_cast<int>(g_villagers.areas.size()));
    return !g_villagers.query.empty() || area != 0;
}

void villager_rebuild() {
    VillagerView& view = g_villagers;
    const uint32_t version = save_version();
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    const int keep = villager_selected();
    const std::vector<int> all = features::villager_ids(payload, version);
    view.total = static_cast<int>(all.size());

    // Zones: "all" plus every distinct home stage id, ascending (PokoHex).
    std::vector<int> stages;
    for (int index : all) {
        features::Villager entry;
        if (features::villager(payload, version, index, entry))
            stages.push_back(entry.home.stage_id);
    }
    std::sort(stages.begin(), stages.end());
    stages.erase(std::unique(stages.begin(), stages.end()), stages.end());
    view.areas.assign(1, -1);
    view.area_labels.assign(1, TR_NOOP("Todas las zonas"));
    for (int stage : stages) {
        std::string label = area_name(stage);
        int uses = 0;  // two zones sharing a name carry their id
        for (int other : stages)
            if (area_name(other) == label) ++uses;
        if (uses > 1) label += " (" + std::to_string(stage) + ")";
        view.areas.push_back(stage);
        view.area_labels.push_back(label);
    }
    view.area = ui::clamp_index(view.area, static_cast<int>(view.areas.size()));

    const int stage = view.areas[view.area];
    const std::string query = ui::fold_search(view.query);
    std::string id_query = query;
    if (!id_query.empty() && id_query[0] == '#') id_query.erase(0, 1);
    std::vector<VillagerSortRow> rows;
    for (int index : all) {
        features::Villager entry;
        if (!features::villager(payload, version, index, entry)) continue;
        if (stage >= 0 && entry.home.stage_id != stage) continue;
        if (!query.empty()) {
            const std::string name = ui::fold_search(villager_name(index));
            char padded[16];
            std::snprintf(padded, sizeof(padded), "%04d", index);
            const bool match =
                name.find(query) != std::string::npos ||
                (!id_query.empty() &&
                 (std::to_string(index).find(id_query) != std::string::npos ||
                  std::string(padded).find(id_query) != std::string::npos));
            if (!match) continue;
        }
        rows.push_back(VillagerSortRow{ui::fold_search(villager_name(index)), index});
    }
    std::sort(rows.begin(), rows.end());
    view.ids.clear();
    view.ids.reserve(rows.size());
    for (const VillagerSortRow& row : rows) view.ids.push_back(row.index);
    view.nav = ui::ListNav{};
    for (size_t i = 0; i < view.ids.size(); ++i)
        if (view.ids[i] == keep) view.nav.selected = static_cast<int>(i);
    view.built_query = view.query;
    view.built_area = view.area;
    view.valid = true;
}

void villager_rebuild_if_needed() {
    if (g_villagers.valid && g_villagers.built_query == g_villagers.query &&
        g_villagers.built_area == g_villagers.area)
        return;
    villager_rebuild();
}

void villager_search() {
    std::string query = g_villagers.query;
    if (!ask_text(tr("Buscar habitante (nombre o ID)"), query, query, false, 24, true)) return;
    g_villagers.query = query;
    g_villagers.valid = false;
    villager_rebuild_if_needed();
    const int count = static_cast<int>(g_villagers.ids.size());
    if (query.empty())
        set_status(tr("Búsqueda quitada"));
    else
        set_status(trf("Buscar: «{0}»  ·  {1} de {2} habitantes",
                       {query, std::to_string(count), std::to_string(g_villagers.total)}),
                   count ? Level::Info : Level::Warn);
}

void villager_cycle_area() {
    const int count = static_cast<int>(g_villagers.areas.size());
    if (count <= 1) {
        set_status(tr("Todos los habitantes están en la misma zona"), Level::Warn);
        return;
    }
    g_villagers.area = (ui::clamp_index(g_villagers.area, count) + 1) % count;
    g_villagers.valid = false;
    villager_rebuild_if_needed();
    set_status(trf("Zona: {0}  ·  {1} de {2} habitantes",
                   {tr(g_villagers.area_labels[g_villagers.area]),
                    std::to_string(g_villagers.ids.size()),
                    std::to_string(g_villagers.total)}));
}

// Applies the friendship through the backend (which validates the write);
// the value is clamped to 0..max(170, original) first.
void villager_set_friendship(int index, int value) {
    features::Villager entry;
    const uint32_t version = save_version();
    if (!features::villager(g_editor.save.payload(), version, index, entry)) {
        set_status(tr("No se puede leer el habitante"), Level::Error);
        return;
    }
    const int target = std::max(0, std::min(villager_max_friendship(index), value));
    if (target == entry.friendship) return;
    std::string error;
    if (!features::set_friendship(g_editor.save.payload(), version, index,
                                  static_cast<uint16_t>(target), error,
                                  static_cast<uint16_t>(villager_max_friendship(index)))) {
        set_status(trf("Amistad: {0}", {error}), Level::Error);
        return;
    }
    g_editor.save.mark_dirty();
    set_status(trf("Amistad de {0}: {1}", {villager_name(index), std::to_string(target)}),
               Level::Ok);
}

void villager_set_name_conversation(int index, bool finished) {
    std::string error;
    if (!features::set_name_conversation_finished(g_editor.save.payload(), save_version(), index,
                                                  finished, error)) {
        set_status(trf("Conversación del nombre: {0}", {error}), Level::Error);
        return;
    }
    g_editor.save.mark_dirty();
    set_status(trf("Conversación del nombre: {0}",
                   {finished ? tr("terminada") : tr("no terminada")}),
               Level::Ok);
}

// Copies the resident's 374 bytes back from the payload as loaded. The home
// record is a separate structure and is never edited by this tab.
void villager_restore(int index) {
    const std::vector<uint8_t>& before = g_editor.save.original_payload();
    std::vector<uint8_t>& payload = g_editor.save.payload();
    const std::ptrdiff_t offset =
        static_cast<std::ptrdiff_t>(index) * static_cast<std::ptrdiff_t>(features::kVillagerSize);
    if (!g_editor.save.loaded() || before.size() != payload.size() ||
        offset + static_cast<std::ptrdiff_t>(features::kVillagerSize) >
            static_cast<std::ptrdiff_t>(payload.size())) {
        set_status(tr("No se puede deshacer: el save no está cargado"), Level::Error);
        return;
    }
    std::copy_n(before.begin() + offset, features::kVillagerSize, payload.begin() + offset);
    g_editor.save.mark_dirty();
    set_status(trf("{0} como al abrir", {villager_name(index)}), Level::Ok);
}

void villager_edit_friendship_exact(int index) {
    features::Villager entry;
    if (!features::villager(g_editor.save.payload(), save_version(), index, entry)) {
        set_status(tr("No se puede leer el habitante"), Level::Error);
        return;
    }
    const int maximum = villager_max_friendship(index);
    const std::string header = trf("Amistad (0 a {0})", {std::to_string(maximum)});
    std::string text = std::to_string(entry.friendship);
    if (!ask_text(header.c_str(), text, text, true, 5, true)) return;
    int64_t value = 0;
    switch (ui::parse_number(text, 0, maximum, value)) {
    case ui::NumberParse::Ok:
        villager_set_friendship(index, static_cast<int>(value));
        break;
    case ui::NumberParse::Clamped:
        villager_set_friendship(index, maximum);
        set_status(trf("Amistad: máximo {0}", {std::to_string(maximum)}), Level::Warn);
        break;
    case ui::NumberParse::Empty:
        set_status(tr("Valor vacío: no se cambia nada"), Level::Warn);
        break;
    default:
        set_status(trf("Valor no válido «{0}»: escribe solo cifras", {text}), Level::Error);
        break;
    }
}

void open_villager_menu(int index) {
    features::Villager entry;
    if (!features::villager(g_editor.save.payload(), save_version(), index, entry)) {
        set_status(tr("No se puede leer el habitante"), Level::Error);
        return;
    }
    const int maximum = villager_max_friendship(index);
    const bool finished = entry.name_conversation_finished;
    g_villager_menu_index = index;
    ui::menu_open(
        g_menu, MenuFeature,
        trf("{0}  ·  amistad {1}", {villager_name(index), std::to_string(entry.friendship)}),
        {{tr("Amistad exacta…"), trf("0 a {0}", {std::to_string(maximum)}), 1, true},
         {trf("Amistad máxima ({0})", {std::to_string(maximum)}), "", 2,
          entry.friendship != maximum},
         {finished ? tr("Conversación del nombre: marcar no terminada")
                   : tr("Conversación del nombre: marcar terminada"),
          "", 3, true},
         {tr("Deshacer cambios de este habitante"), "", 4, villager_changed(index)}});
}

void villagers_reset() {
    g_villagers = VillagerView{};
    g_villager_menu_index = -1;
}

void villagers_enter() {
    g_villagers.valid = false;  // rebuild once, keeping the selection when possible
    g_villager_menu_index = -1;
    villager_rebuild_if_needed();
}

void villagers_draw(int top, int height) {
    if (!feature_tabs_usable()) {
        draw_text(g.fonts.body, 44, top + 24, kWarn,
                  tr("Habitantes solo está disponible en saves 2.0.1 o 3.0.0 con los datos del juego."));
        draw_text(g.fonts.small, 44, top + 60, kDim,
                  tr("Carga un save 2.0.1 o 3.0.0 con romfs:/data para editar residentes."));
        return;
    }
    villager_rebuild_if_needed();
    const int count = static_cast<int>(g_villagers.ids.size());
    const int area = ui::clamp_index(g_villagers.area, static_cast<int>(g_villagers.areas.size()));
    std::string bar;
    SDL_Color bar_color = kDim;
    if (villager_filter_active()) {
        bar = tr("Filtro:");
        if (!g_villagers.query.empty()) bar += " «" + g_villagers.query + "»";
        if (area != 0) bar += " " + tr(g_villagers.area_labels[area]);
        bar += trf("  ·  {0} de {1} habitantes  ·  B quita el filtro",
                   {std::to_string(count), std::to_string(g_villagers.total)});
        bar_color = kCyan;
    } else {
        bar = trf("1050 residentes  ·  {0} con datos  ·  X busca  ·  Y cambia de zona",
                  {std::to_string(g_villagers.total)});
    }
    draw_fit(g.fonts.small, 44, top + 8, kWidth - 100, bar_color, bar);

    // List (left).
    const int list_top = top + 34;
    const int visible = std::max(1, (top + height - 6 - list_top) / kRowHeight);
    ui::nav_fit(g_villagers.nav, count, visible);
    g_geom[LFeat] = Geom{visible, kRowHeight};
    const uint32_t version = save_version();
    for (int row = 0; row < visible; ++row) {
        const int index = g_villagers.nav.scroll + row;
        if (index >= count) break;
        const int resident = g_villagers.ids[index];
        features::Villager entry;
        const bool ok = features::villager(g_editor.save.payload(), version, resident, entry);
        const int ry = list_top + row * kRowHeight;
        const bool selected = index == g_villagers.nav.selected;
        draw_row_bg(30, ry + 1, kVillagerListW, kRowHeight - 2, selected,
                    SDL_Color{0, 0, 0, 0});
        char id_text[16];
        std::snprintf(id_text, sizeof(id_text), "#%04d", resident);
        draw_fit(g.fonts.body, 44, ry + 8, 300, selected ? kInk : kSoft, villager_name(resident));
        draw_text(g.fonts.small, 360, ry + 13, kDim, id_text);
        if (ok)
            draw_right(g.fonts.small, 30 + kVillagerListW - 60, ry + 13, kDim,
                       trf("amistad {0}", {std::to_string(entry.friendship)}));
        if (villager_changed(resident))
            draw_text(g.fonts.small, 30 + kVillagerListW - 44, ry + 13, kWarn, "•");
        add_hit(30, ry + 1, kVillagerListW, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
    draw_list_scrollbar(30 + kVillagerListW + 4, list_top, visible * kRowHeight, count, visible,
                        g_villagers.nav.scroll);
    if (count == 0)
        draw_fit(g.fonts.body, 44, list_top + 12, kVillagerListW - 20, kDim,
                 tr("Ningún habitante coincide con el filtro. Pulsa B para quitarlo."));

    // Detail panel (right).
    const int dx = 30 + kVillagerListW + 20;
    const int dw = kWidth - 30 - dx;
    const int dh = top + height - 6 - list_top;
    fill_rect(dx, list_top, dw, dh, kDeep);
    stroke_rect(dx, list_top, dw, dh, kDeck);
    const int resident = villager_selected();
    features::Villager entry;
    if (resident < 0 || !features::villager(g_editor.save.payload(), version, resident, entry)) {
        draw_text(g.fonts.small, dx + 16, list_top + 14, kDim,
                  count ? tr("Selecciona un habitante.") : tr("Sin habitantes que mostrar."));
        return;
    }
    features::Villager before;
    const bool before_ok =
        features::villager(g_editor.save.original_payload(), version, resident, before);
    const int maximum = villager_max_friendship(resident);
    int y = list_top + 14;
    draw_fit(g.fonts.title, dx + 16, y, dw - 32, kInk, villager_name(resident));
    y += 46;
    char id_text[16];
    std::snprintf(id_text, sizeof(id_text), "#%04d", resident);
    auto row = [&](const std::string& label, const std::string& value, SDL_Color color) {
        draw_fit(g.fonts.small, dx + 16, y, dw - 160, kDim, label);
        draw_right(g.fonts.small, dx + dw - 16, y, color, value);
        y += 26;
    };
    row("ID", id_text, kSoft);
    const bool friendship_changed = before_ok && entry.friendship != before.friendship;
    row(tr("Amistad"), std::to_string(entry.friendship) + " / " + std::to_string(maximum),
        friendship_changed ? kWarn : kInk);
    if (friendship_changed) {
        draw_text(g.fonts.small, dx + 16, y, kWarn,
                  trf("(al abrir: {0})", {std::to_string(before.friendship)}));
        y += 26;
    }
    row(tr("Puntos de agradecimiento"), std::to_string(entry.thank_points), kSoft);
    row(tr("Nivel de regalo recibido"), std::to_string(entry.received_present_level), kSoft);
    row(tr("Esperando regalo"), entry.waiting_for_present ? tr("Sí") : tr("No"), kSoft);
    const bool conversation_changed =
        before_ok && entry.name_conversation_finished != before.name_conversation_finished;
    row(tr("Conversación del nombre"),
        entry.name_conversation_finished ? tr("Terminada") : tr("No terminada"),
        conversation_changed ? kWarn : kSoft);
    if (conversation_changed) {
        draw_text(g.fonts.small, dx + 16, y, kWarn,
                  trf("(al abrir: {0})",
                      {before.name_conversation_finished ? tr("terminada")
                                                         : tr("no terminada")}));
        y += 26;
    }
    if (entry.home.type == 0) {
        row(tr("Casa"), tr("Sin casa asignada"), kDim);
    } else {
        row(tr("Casa (zona)"), area_name(entry.home.stage_id), kSoft);
        row(tr("ID de casa"), std::to_string(entry.home.unique_id), kSoft);
        row(tr("Último bloque"),
            std::to_string(entry.home.block_x) + ", " + std::to_string(entry.home.block_y) + ", " +
                std::to_string(entry.home.block_z),
            kSoft);
    }
    draw_fit(g.fonts.small, dx + 16, list_top + dh - 26, dw - 32, kDim,
             tr("←/→ amistad  ·  A opciones"));
}

void villagers_hints(std::vector<Hint>& hints) {
    if (!feature_tabs_usable()) return;
    hints.push_back({kA, "A", tr("opciones")});
    hints.push_back({0, arrows_lr(), tr("amistad")});
    hints.push_back({kX, "X", tr("buscar")});
    hints.push_back({kY, "Y", tr("zona")});
    if (villager_filter_active()) hints.push_back({kB, "B", tr("quitar filtro")});
}

void villagers_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    if (!feature_tabs_usable()) return;
    villager_rebuild_if_needed();
    if (down & kX) {
        villager_search();
        return;
    }
    if (down & kY) {
        villager_cycle_area();
        return;
    }
    const int count = static_cast<int>(g_villagers.ids.size());
    const int page = std::max(1, g_geom[LFeat].visible - 1);
    if (down & (kUp | kDown | kL | kR)) {
        if (down & kUp) ui::nav_move(g_villagers.nav, count, -1, pressed & kUp);
        else if (down & kDown) ui::nav_move(g_villagers.nav, count, 1, pressed & kDown);
        else if (down & kL) ui::nav_move(g_villagers.nav, count, -page, false);
        else ui::nav_move(g_villagers.nav, count, page, false);
        return;
    }
    if (down & kA) {
        const int resident = villager_selected();
        if (resident < 0) set_status(tr("No hay habitantes que editar"), Level::Warn);
        else open_villager_menu(resident);
        return;
    }
    if (down & (kLeft | kRight)) {
        const int resident = villager_selected();
        if (resident < 0) return;
        const uint64_t button = (down & kLeft) ? kLeft : kRight;
        const int step = ui::accel_step(rep.held_ms(button, now));
        features::Villager entry;
        if (!features::villager(g_editor.save.payload(), save_version(), resident, entry)) return;
        villager_set_friendship(resident, static_cast<int>(entry.friendship) +
                                                (button == kLeft ? -step : step));
    }
}

bool villagers_back() {
    if (!villager_filter_active()) return false;
    g_villagers.query.clear();
    g_villagers.area = 0;
    g_villagers.valid = false;
    villager_rebuild_if_needed();
    set_status(tr("Filtro quitado"));
    return true;
}

ui::ListNav* villagers_nav(int list, int& count) {
    if (list != LFeat || !feature_tabs_usable()) {
        count = 0;
        return nullptr;
    }
    count = static_cast<int>(g_villagers.ids.size());
    return &g_villagers.nav;
}

void villagers_menu_choice(int id) {
    const int resident = g_villager_menu_index;
    g_menu.active = false;  // every choice closes the menu and may open a dialog
    g_villager_menu_index = -1;
    if (resident < 0 || resident >= features::kVillagerCount) return;
    if (id == 1) {
        villager_edit_friendship_exact(resident);
    } else if (id == 2) {
        villager_set_friendship(resident, villager_max_friendship(resident));
    } else if (id == 3) {
        features::Villager entry;
        if (!features::villager(g_editor.save.payload(), save_version(), resident, entry)) return;
        villager_set_name_conversation(resident, !entry.name_conversation_finished);
    } else if (id == 4) {
        villager_restore(resident);
    }
}
