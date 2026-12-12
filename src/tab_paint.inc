// Inventory paint editor (port of PokoHex ItemPaintEditor + Item.Paint and
// ItemPaintInfo). Opened from the slot menu ("Pintura…", id 6).
//
// The paint of a slot is packed in the high bits of its raw value
// (features::decode_paint): the first byte (bits 13..20) holds colour 1 or,
// when it is 32..131, pattern 1..100; colour 2 is bits 21..25 and colour 3 is
// bits 26..30. How many colours an item supports (1..3) and whether it accepts
// a pattern come from romfs/data/item_paint.bin (features::paint_color_count /
// paint_allows_pattern on item_paint_flags(id)).
//
// The editor is a MenuPaint menu (context MenuPaint): a main menu with one
// entry per editable part, a 19-colour list per part (0 "Por defecto" .. 18)
// and a numeric prompt for the pattern. g_paint remembers the slot it was
// opened for: the cursor may have moved (or the inventory been filtered) by
// the time a choice arrives, so the slot is never taken from the cursor again.

enum PaintScreen { kPaintMain = 0, kPaintColors };

struct PaintUi {
    int slot = -1;
    int screen = kPaintMain;
    int target = 1;  // colour being chosen: 1, 2 or 3
} g_paint;

// Defined below: the applies and the prompts reopen the main menu refreshed.
void paint_open(int slot);

// True when the slot holds an item that can be painted (2.0.1 + paint table).
bool paint_available(int slot) {
    if (!feature_tabs_usable() || slot < 0 || slot >= SaveFile::kInventoryCount) return false;
    const ItemSlot& item = g_editor.save.item(slot);
    if (item.empty()) return false;
    return features::paint_color_count(item_paint_flags(item.item_id())) > 0;
}

// Short current paint for the slot menu detail, e.g. "Rojo / Azul".
// PokoHex ItemPaintInfo.GetDescription: "" when the paint is the default one
// (or the item cannot be painted), otherwise the used colours / pattern joined
// with " / ".
std::string paint_summary(int slot) {
    if (!paint_available(slot)) return "";
    const ItemSlot& item = g_editor.save.item(slot);
    const int count = features::paint_color_count(item_paint_flags(item.item_id()));
    if (count <= 0) return "";
    const features::ItemPaint paint = features::decode_paint(item.raw());
    if (paint.pattern == 0 && paint.color1 == 0 && (count < 2 || paint.color2 == 0) &&
        (count < 3 || paint.color3 == 0))
        return "";
    std::string parts[3];
    parts[0] = paint.pattern != 0 ? trf("Estampado {0}", {std::to_string(paint.pattern)})
                                  : paint_color_name(paint.color1);
    parts[1] = paint_color_name(paint.color2);
    parts[2] = paint_color_name(paint.color3);
    std::string text = parts[0];
    for (int i = 1; i < count; ++i) text += " / " + parts[i];
    return text;
}

// Writes the paint through the backend (which validates it and may also mark a
// brand new item as collected) and reopens the main menu refreshed.
void paint_apply(int slot, const features::ItemPaint& paint, const std::string& note) {
    const uint8_t flags = item_paint_flags(g_editor.save.item(slot).item_id());
    std::string error;
    if (!features::paint_item(g_editor.save.payload(), save_version(), g_editor.save.item(slot),
                              flags, paint, error)) {
        log_printf("paint slot %d FAILED: %s", slot, error.c_str());
        set_status(trf("Pintura: {0}", {error}), Level::Error);
        paint_open(slot);  // keep the editor open so another value can be chosen
        return;
    }
    g_editor.save.mark_dirty();
    set_status(note, Level::Ok);
    paint_open(slot);
}

// The 19 colours of one part (0 "Por defecto" .. 18), the current one marked.
void paint_open_colors(int slot, int target) {
    const features::ItemPaint paint = features::decode_paint(g_editor.save.item(slot).raw());
    const int current = target == 2 ? paint.color2 : target == 3 ? paint.color3 : paint.color1;
    std::vector<ui::MenuItem> items;
    for (int color = 0; color <= features::kPaintColorCount; ++color)
        items.push_back(
            {paint_color_name(color), color == current ? tr("actual") : "", color, true});
    // A value outside the known colours (the field has 5 bits) stays choosable,
    // like PokoHex's "Unknown (N)", so opening the list never loses it.
    if (current > features::kPaintColorCount)
        items.push_back({paint_color_name(current), tr("actual"), current, true});
    g_paint.screen = kPaintColors;
    g_paint.target = target;
    ui::menu_open(g_menu, MenuPaint,
                  trf("Color {0} de {1}",
                      {std::to_string(target), item_label(g_editor.save.item(slot).item_id())}),
                  items);
    // The cursor starts on the colour the slot has now.
    g_menu.nav.selected = current > features::kPaintColorCount
                              ? static_cast<int>(g_menu.items.size()) - 1
                              : ui::clamp_index(current, static_cast<int>(g_menu.items.size()));
}

// "Estampado…": a number 0..100 (0 = sin estampado), typed on the keyboard.
void paint_ask_pattern(int slot) {
    const uint8_t flags = item_paint_flags(g_editor.save.item(slot).item_id());
    const features::ItemPaint paint = features::decode_paint(g_editor.save.item(slot).raw());
    std::string text = std::to_string(paint.pattern);
    if (!ask_text(tr("Estampado (0 a 100; 0 = sin estampado)"), text, text, true, 3, true)) return;
    int64_t value = 0;
    switch (ui::parse_number(text, 0, features::kPaintPatternCount, value)) {
    case ui::NumberParse::Ok:
    case ui::NumberParse::Clamped:
        break;
    case ui::NumberParse::Empty:
        set_status(tr("Valor vacío: no se cambia nada"), Level::Warn);
        return;
    default:
        set_status(trf("Valor no válido «{0}»: escribe solo cifras", {text}), Level::Error);
        return;
    }
    if (value != 0 && !features::paint_allows_pattern(flags)) {
        set_status(tr("Este objeto no admite estampados"), Level::Warn);
        return;
    }
    features::ItemPaint next = paint;
    next.pattern = static_cast<uint16_t>(value);
    if (next == paint) {
        set_status(tr("Estampado sin cambios"));
        paint_open(slot);
        return;
    }
    paint_apply(slot, next,
                value == 0 ? tr("Estampado quitado")
                           : trf("Estampado: {0}", {std::to_string(value)}));
}

void paint_apply_color(int slot, int target, int color) {
    const features::ItemPaint paint = features::decode_paint(g_editor.save.item(slot).raw());
    features::ItemPaint next = paint;
    if (target == 1) next.color1 = static_cast<uint16_t>(color);
    else if (target == 2) next.color2 = static_cast<uint16_t>(color);
    else next.color3 = static_cast<uint16_t>(color);
    if (next == paint) {
        set_status(tr("Color sin cambios"));
        paint_open(slot);
        return;
    }
    paint_apply(slot, next,
                trf("Color {0}: {1}", {std::to_string(target), paint_color_name(color)}));
}

void paint_open(int slot) {
    if (!paint_available(slot)) {
        g_menu.active = false;
        set_status(tr("Este objeto no se puede pintar"), Level::Warn);
        return;
    }
    const ItemSlot& item = g_editor.save.item(slot);
    const uint8_t flags = item_paint_flags(item.item_id());
    const int count = features::paint_color_count(flags);
    const features::ItemPaint paint = features::decode_paint(item.raw());

    g_paint.slot = slot;
    g_paint.screen = kPaintMain;
    g_paint.target = 1;

    std::vector<ui::MenuItem> items;
    // Colour 1 is hidden under a pattern (PokoHex disables it): the entry then
    // shows the pattern and edits it, so the colour exists again when the
    // pattern goes back to 0.
    if (paint.pattern != 0)
        items.push_back({trf("Estampado: {0}", {std::to_string(paint.pattern)}), tr("cambiar"), 1,
                         true});
    else
        items.push_back({trf("Color {0}: {1}", {"1", paint_color_name(paint.color1)}), "", 1,
                         count > 0});
    if (count > 1)
        items.push_back({trf("Color {0}: {1}", {"2", paint_color_name(paint.color2)}), "", 2,
                         true});
    if (count > 2)
        items.push_back({trf("Color {0}: {1}", {"3", paint_color_name(paint.color3)}), "", 3,
                         true});
    if (features::paint_allows_pattern(flags))
        items.push_back({tr("Estampado…"), "0-100", 4, true});
    items.push_back({tr("Quitar pintura"), "", 5, paint != features::ItemPaint{}});

    std::string title = trf("Pintura: {0}", {item_label(item.item_id())});
    const std::string summary = paint_summary(slot);
    if (!summary.empty()) title += "  ·  " + summary;
    ui::menu_open(g_menu, MenuPaint, title, items);
}

void paint_menu_choice(int id) {
    const int slot = g_paint.slot;
    if (slot < 0) {
        g_menu.active = false;
        return;
    }
    if (!paint_available(slot)) {
        g_menu.active = false;
        set_status(tr("La ranura ya no tiene un objeto que se pueda pintar"), Level::Warn);
        return;
    }
    if (g_paint.screen == kPaintColors) {
        if (id >= 0 && id <= 31)  // 0..18 plus a kept unknown value
            paint_apply_color(slot, g_paint.target, id);
        else
            g_menu.active = false;
        return;
    }
    switch (id) {
    case 1:
        if (features::decode_paint(g_editor.save.item(slot).raw()).pattern != 0)
            paint_ask_pattern(slot);  // the entry is labelled "Estampado: N"
        else
            paint_open_colors(slot, 1);
        break;
    case 2:
    case 3: paint_open_colors(slot, id); break;
    case 4: paint_ask_pattern(slot); break;
    case 5: paint_apply(slot, features::ItemPaint{}, tr("Pintura quitada")); break;
    default: g_menu.active = false; break;
    }
}
