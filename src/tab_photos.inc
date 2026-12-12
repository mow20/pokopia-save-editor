// Feature tab: photos (PokoHex PhotoOpEditor.cs + PhotoStyleEditor.cs +
// Core/Save/PhotoOps.cs).
//
// Two sub-views, switched with Y:
//   Retos de foto: public photo ops (1..127) with their state and photo count;
//     A opens reset ("Reiniciar reto…", writes both save files) or "Deshacer
//     todos los reinicios". The right panel previews the op's first JPEG from
//     SCSHDAT.BIN: one texture at a time, decoded with libjpeg at a reduced
//     scale, cached by op id and destroyed on op change, reset and reload.
//   Marcos y filtros: read-only frames (0..63) and filters (0..15), like
//     PokoHex (it does not unlock them either).
//
// SCSHDAT.BIN (48 MB raw in 2.0.1, 82,7 MB in 3.0.0) is loaded on demand the
// first time the ops view is entered, inside with_progress(); a failure is
// shown and never retried on its own (A retries). The file lives only in
// g_shots.file: this tab never keeps a second copy and frees the decoded
// pixels right after creating the texture.
// main.cpp's handle_save() writes SCSHDAT.BIN before CMNDAT.BIN, so the game
// must be closed before saving.

enum PhotosTabView { kPhotosOps = 0, kPhotosStyles = 1 };

struct PhotosStyleRow {
    int index = 0;
    bool filter = false;
};

struct PhotosTabState {
    int view = kPhotosOps;
    ui::ListNav ops_nav;      // public photo ops, ascending
    ui::ListNav styles_nav;   // frames then filters, see styles
    std::vector<int> ops;
    std::vector<PhotosStyleRow> styles;
    std::vector<uint8_t> reset_ops;  // one flag per op id reset by us (128)
    int menu_op = 0;                 // op the open MenuFeature menu acts on
    bool warned = false;             // two-file warning already shown
    SDL_Texture* texture = nullptr;  // preview of texture_op, or null
    int texture_op = 0;
    int texture_w = 0;
    int texture_h = 0;
};
PhotosTabState g_photos_tab;

// ------------------------------------------------------------- libjpeg error

// default error_exit() calls exit(): decode errors must return instead.
struct PhotosJpegError {
    jpeg_error_mgr base;
    jmp_buf jump;
};

void photos_jpeg_error_exit(j_common_ptr info) {
    PhotosJpegError* error = reinterpret_cast<PhotosJpegError*>(info->err);
    longjmp(error->jump, 1);
}

// Hard budget for one preview. The size comes from the JPEG header (damaged
// or crafted files included), so it is checked before the decoder starts and
// again before the texture is uploaded: the UI just shows the op without a
// preview when the file does not fit.
constexpr long kPhotosMaxSourceSide = 16384;          // declared JPEG side
constexpr int kPhotosMaxTextureSide = 2048;           // decoded side
constexpr size_t kPhotosMaxRgbBytes = 8u * 1024u * 1024u;  // decoded RGB24

// Decodes a JPEG from memory into a new RGB24 texture, scaled so that it is at
// most twice the panel (blocks of 8 give 1/1, 1/2, 1/4, 1/8). The pixel buffer
// is freed here; only the texture survives. *texture is untouched on failure.
bool photos_decode_jpeg(const uint8_t* data, size_t size, int max_w, int max_h,
                        SDL_Texture*& texture, int& out_w, int& out_h) {
    // Static storage: its value stays defined after longjmp (an automatic
    // object modified after setjmp would be indeterminate). Single-threaded UI.
    static jpeg_decompress_struct info;
    info = jpeg_decompress_struct{};
    PhotosJpegError error{};
    void* volatile pixels = nullptr;
    info.err = jpeg_std_error(&error.base);
    error.base.error_exit = photos_jpeg_error_exit;
    if (setjmp(error.jump) != 0) {
        jpeg_destroy_decompress(&info);
        std::free(pixels);
        return false;
    }
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, data, static_cast<unsigned long>(size));
    if (jpeg_read_header(&info, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&info);
        return false;
    }
    // Refuse absurd declared dimensions before any decode or allocation.
    const long source_w = static_cast<long>(info.image_width);
    const long source_h = static_cast<long>(info.image_height);
    if (source_w <= 0 || source_h <= 0 || source_w > kPhotosMaxSourceSide ||
        source_h > kPhotosMaxSourceSide) {
        jpeg_destroy_decompress(&info);
        return false;
    }
    info.out_color_space = JCS_RGB;
    int denom = 8;  // smallest scale libjpeg offers, used when 1/1..1/4 do not fit
    for (int candidate = 1; candidate <= 8; candidate *= 2) {
        denom = candidate;
        if (source_w / candidate <= static_cast<long>(max_w) * 2 &&
            source_h / candidate <= static_cast<long>(max_h) * 2)
            break;
    }
    // Output size of the chosen scale, rounded up like libjpeg does. Still over
    // the budget after 1/8: no decode at all.
    const long scaled_w = (source_w + denom - 1) / denom;
    const long scaled_h = (source_h + denom - 1) / denom;
    if (scaled_w > kPhotosMaxTextureSide || scaled_h > kPhotosMaxTextureSide ||
        static_cast<size_t>(scaled_w) * static_cast<size_t>(scaled_h) * 3u > kPhotosMaxRgbBytes) {
        jpeg_destroy_decompress(&info);
        return false;
    }
    info.scale_num = 1;
    info.scale_denom = static_cast<unsigned int>(denom);
    if (jpeg_start_decompress(&info) != TRUE || info.output_components != 3) {
        jpeg_destroy_decompress(&info);
        return false;
    }
    const int width = static_cast<int>(info.output_width);
    const int height = static_cast<int>(info.output_height);
    // The real output can differ from the estimate: check it too.
    if (width <= 0 || height <= 0 || width > kPhotosMaxTextureSide ||
        height > kPhotosMaxTextureSide ||
        static_cast<size_t>(width) * static_cast<size_t>(height) * 3u > kPhotosMaxRgbBytes) {
        jpeg_destroy_decompress(&info);
        return false;
    }
    const int stride = width * 3;
    pixels = std::malloc(static_cast<size_t>(stride) * static_cast<size_t>(height));
    if (!pixels) {
        jpeg_destroy_decompress(&info);
        return false;
    }
    unsigned char* buffer = static_cast<unsigned char*>(pixels);
    while (info.output_scanline < info.output_height) {
        JSAMPROW row = buffer + static_cast<size_t>(info.output_scanline) * stride;
        if (jpeg_read_scanlines(&info, &row, 1) != 1) {
            jpeg_destroy_decompress(&info);
            std::free(pixels);
            return false;
        }
    }
    jpeg_finish_decompress(&info);
    jpeg_destroy_decompress(&info);
    SDL_Texture* created = SDL_CreateTexture(g.renderer, SDL_PIXELFORMAT_RGB24,
                                             SDL_TEXTUREACCESS_STATIC, width, height);
    if (!created) {
        std::free(pixels);
        return false;
    }
    // A texture whose upload failed is never cached as a valid preview.
    if (SDL_UpdateTexture(created, nullptr, buffer, stride) != 0) {
        SDL_DestroyTexture(created);
        std::free(pixels);
        return false;
    }
    std::free(pixels);
    texture = created;
    out_w = width;
    out_h = height;
    return true;
}

// ------------------------------------------------------------------- state

void photos_drop_texture() {
    if (g_photos_tab.texture) SDL_DestroyTexture(g_photos_tab.texture);
    g_photos_tab.texture = nullptr;
    g_photos_tab.texture_op = 0;
    g_photos_tab.texture_w = 0;
    g_photos_tab.texture_h = 0;
}

// Keeps reset_ops only while SCSHDAT is edited or the CMNDAT history is
// pending: after a verified save (or an undo) both files are back to their
// loaded state and no op is "changed" any more.
void photos_sync_state() {
    if (g_photos_tab.reset_ops.size() != static_cast<size_t>(features::kPhotoHistorySize)) {
        g_photos_tab.reset_ops.assign(features::kPhotoHistorySize, 0);
        return;
    }
    if (!(g_shots.file.is_edited() || g_shots.file.history_pending())) {
        for (uint8_t& flag : g_photos_tab.reset_ops) flag = 0;
    }
}

void photos_build_lists() {
    g_photos_tab.ops.clear();
    g_photos_tab.styles.clear();
    if (!g_gamedata_ok) return;
    for (int i = 1; i < features::kPhotoHistorySize; ++i)
        if (photo_op_is_public(i)) g_photos_tab.ops.push_back(i);
    for (int i = 0; i < features::kPhotoFrameCount; ++i)
        if (photo_style_is_public(i, false))
            g_photos_tab.styles.push_back(PhotosStyleRow{i, false});
    for (int i = 0; i < features::kPhotoFilterCount; ++i)
        if (photo_style_is_public(i, true))
            g_photos_tab.styles.push_back(PhotosStyleRow{i, true});
    g_photos_tab.ops_nav.selected =
        ui::clamp_index(g_photos_tab.ops_nav.selected, static_cast<int>(g_photos_tab.ops.size()));
    g_photos_tab.styles_nav.selected = ui::clamp_index(
        g_photos_tab.styles_nav.selected, static_cast<int>(g_photos_tab.styles.size()));
}

// The 128 PhotoHistory bytes inside the CMNDAT payload, or null.
const uint8_t* photos_history_ptr() {
    if (!g_editor.save.loaded() || !features_available(save_version())) return nullptr;
    const std::vector<uint8_t>& payload = g_editor.save.payload();
    if (payload.size() < features::kPhotoHistoryOffset + features::kPhotoHistorySize)
        return nullptr;
    return payload.data() + features::kPhotoHistoryOffset;
}

bool photos_history_changed() {
    if (!g_editor.save.loaded()) return false;
    const std::vector<uint8_t>& now = g_editor.save.payload();
    const std::vector<uint8_t>& was = g_editor.save.original_payload();
    const size_t at = features::kPhotoHistoryOffset;
    if (now.size() < at + features::kPhotoHistorySize ||
        was.size() < at + features::kPhotoHistorySize)
        return false;
    return std::memcmp(now.data() + at, was.data() + at, features::kPhotoHistorySize) != 0;
}

bool photos_completed(int op) {
    bool completed = false;
    features::photo_completed(g_editor.save.payload(), save_version(), op, completed);
    return completed;
}

// An op is marked changed when its history byte moved or when we cleared its
// entries (a reset of an op that was not completed leaves the byte alone).
bool photos_op_changed(int op) {
    if (op < 1 || op >= features::kPhotoHistorySize) return false;
    if (g_editor.save.loaded()) {
        const std::vector<uint8_t>& now = g_editor.save.payload();
        const std::vector<uint8_t>& was = g_editor.save.original_payload();
        const size_t at = features::kPhotoHistoryOffset + static_cast<size_t>(op);
        if (now.size() > at && was.size() > at && now[at] != was[at]) return true;
    }
    return (g_shots.file.is_edited() || g_shots.file.history_pending()) &&
           op < static_cast<int>(g_photos_tab.reset_ops.size()) &&
           g_photos_tab.reset_ops[op] != 0;
}

bool photos_can_undo() {
    // After SCSHDAT.BIN was written the deleted photos are gone: restoring
    // only the history would leave "completed" challenges without photos.
    return g_shots.file.loaded() &&
           ((g_shots.file.is_edited() || g_shots.file.history_pending()) ||
            (photos_history_changed() && !g_shots.committed));
}

// A partial save (SCSHDAT.BIN written in this session, CMNDAT.BIN not) or a
// SCSHDAT left in an unknown state means the two files may disagree: another
// reset could say "restored" while the photos are already gone, so both
// undo actions and new resets stay disabled until the save is reopened.
bool photos_ops_blocked() {
    return g_shots.committed || g_shots.file.recovery_pending() ||
           g_shots.file.reopen_required();
}

std::string photos_block_banner() {
    if (g_shots.file.reopen_required())
        return tr("SCSHDAT.BIN se restauró y verificó en disco, pero no se pudo recargar en "
                  "memoria: cierra y vuelve a abrir el save completo. No se guarda nada.");
    if (g_shots.file.recovery_pending())
        return tr("SCSHDAT.BIN quedó en un estado desconocido: revísalo desde el PC; reabre el "
                  "save.");
    return tr("Guardado parcial: SCSHDAT.BIN y CMNDAT.BIN no coinciden. Guarda de nuevo (+) o "
              "restaura desde el PC; no se pueden hacer más reinicios hasta reabrir el save.");
}

// Short reason shown as the detail of the disabled menu items.
std::string photos_block_detail() {
    if (g_shots.file.reopen_required())
        return tr("fotos restauradas en disco: reabre el save entero");
    if (g_shots.file.recovery_pending())
        return tr("SCSHDAT.BIN en estado desconocido: reabre el save");
    return tr("guardado parcial: completa el guardado o reabre el save");
}

std::string photos_block_status() {
    if (g_shots.file.reopen_required())
        return tr("SCSHDAT.BIN restaurado en disco: cierra y reabre el save completo; no se "
                  "guarda nada hasta entonces");
    if (g_shots.file.recovery_pending())
        return tr("SCSHDAT.BIN quedó en un estado desconocido: reabre el save y revísalo desde el "
                  "PC");
    return tr("Guardado parcial de fotos: guarda de nuevo (+) o restaura desde el PC antes de "
              "reiniciar");
}

void photos_warn_once() {
    if (g_photos_tab.warned) return;
    g_photos_tab.warned = true;
    set_status(tr("Reiniciar borra fotos de SCSHDAT.BIN y su historial en CMNDAT.BIN: cierra el "
                  "juego antes de guardar."),
               Level::Warn);
}

// ---------------------------------------------------------------- loading

// Loads G00/SCSHDAT.BIN once per save. retry is only the explicit "Reintentar"
// (A after a failure): nothing else clears g_shots.tried.
bool photos_supported();

bool photos_ensure_shots(bool retry = false) {
    if (!photos_supported()) return false;
    if (retry) g_shots.tried = false;
    if (g_shots.file.loaded() || g_shots.tried) return g_shots.file.loaded();
    if (!g_editor.save.loaded()) return false;
    g_shots.tried = true;
    g_shots.error.clear();
    const std::string path = join(g_editor.folder, "G00/SCSHDAT.BIN");
    std::string error;
    bool ok = with_progress(
        tr("Cargando fotos…"),
        trf("{0}  ·  SCSHDAT.BIN son 48 MB (2.0.1) u 82,7 MB (3.0.0) descomprimidos", {path}),
        [&] { return g_shots.file.load(path, error); });
    if (ok && !photo_version_matches(save_version(), g_shots.file.version())) {
        g_shots.file = ScreenshotSave{};
        error = tr("SCSHDAT.BIN es de otra versión que CMNDAT.BIN; no se abren las fotos.");
        ok = false;
    }
    if (!ok) {
        g_shots.error = error.empty() ? tr("no se pudo leer SCSHDAT.BIN") : error;
        set_status(trf("No se pudieron cargar las fotos: {0}", {g_shots.error}), Level::Warn);
        log_printf("photos load FAILED: %s (%s)", path.c_str(), g_shots.error.c_str());
    } else {
        log_printf("photos load OK: %s (%d entradas)", path.c_str(),
                   static_cast<int>(g_shots.file.entries().size()));
    }
    return ok;
}

int photos_selected_op() {
    if (g_photos_tab.ops.empty()) return 0;
    return g_photos_tab.ops[ui::clamp_index(g_photos_tab.ops_nav.selected,
                                            static_cast<int>(g_photos_tab.ops.size()))];
}

// ------------------------------------------------------------------ editing

void photos_apply_reset(int op) {
    if (photos_ops_blocked()) {
        set_status(photos_block_status(), Level::Warn);
        return;
    }
    std::vector<uint8_t>& payload = g_editor.save.payload();
    const std::vector<uint8_t>& original = g_editor.save.original_payload();
    if (payload.size() < features::kPhotoHistoryOffset + features::kPhotoHistorySize ||
        original.size() != payload.size()) {
        set_status(tr("El save no tiene la tabla de retos: no se reinicia"), Level::Error);
        log_printf("photos reset FAILED: payload %zu/%zu", payload.size(), original.size());
        return;
    }
    const std::string name = photo_op_name(op);
    const size_t photos = g_shots.file.photos_for(static_cast<uint32_t>(op)).size();
    std::string error;
    if (!g_shots.file.reset(static_cast<uint32_t>(op),
                            payload.data() + features::kPhotoHistoryOffset, error)) {
        set_status(trf("No se pudo reiniciar el reto: {0}", {error}), Level::Error);
        log_printf("photos reset FAILED op=%d: %s", op, error.c_str());
        return;
    }
    g_editor.save.mark_dirty();
    photos_sync_state();
    if (op < static_cast<int>(g_photos_tab.reset_ops.size())) g_photos_tab.reset_ops[op] = 1;
    photos_drop_texture();
    const std::string count = std::to_string(photos);
    set_status(photos == 1
                   ? trf("Reto «{0}» reiniciado ({1} foto borrada). Cierra el juego antes de "
                         "guardar.",
                         {name, count})
                   : trf("Reto «{0}» reiniciado ({1} fotos borradas). Cierra el juego antes de "
                         "guardar.",
                         {name, count}),
               Level::Ok);
    log_printf("photos reset op=%d photos=%zu", op, photos);
}

void photos_undo_resets() {
    if (photos_ops_blocked()) {
        set_status(photos_block_status(), Level::Warn);
        return;
    }
    g_shots.file.undo_all();
    if (g_editor.save.loaded()) {
        std::vector<uint8_t>& payload = g_editor.save.payload();
        const std::vector<uint8_t>& original = g_editor.save.original_payload();
        const size_t at = features::kPhotoHistoryOffset;
        if (payload.size() >= at + features::kPhotoHistorySize &&
            original.size() >= at + features::kPhotoHistorySize) {
            std::memcpy(payload.data() + at, original.data() + at, features::kPhotoHistorySize);
            g_editor.save.mark_dirty();
        }
    }
    photos_sync_state();
    for (uint8_t& flag : g_photos_tab.reset_ops) flag = 0;
    photos_drop_texture();
    set_status(tr("Reinicios de fotos deshechos"), Level::Ok);
    log_printf("photos undo all");
}

// ---------------------------------------------------------------- menus

void photos_open_confirm(int op) {
    const size_t photos = g_shots.file.photos_for(static_cast<uint32_t>(op)).size();
    const std::string count = std::to_string(photos);
    std::string label;
    if (photos > 0)
        label = photos == 1
                    ? trf("Sí, reiniciar (borra {0} foto y lo marca pendiente)", {count})
                    : trf("Sí, reiniciar (borra {0} fotos y lo marca pendiente)", {count});
    else
        label = tr("Sí, reiniciar (lo marca pendiente)");
    ui::menu_open(g_menu, MenuFeature, tr("Reiniciar reto"),
                  {{label, photo_op_name(op), 3, true}, {tr("Cancelar"), "", 2, true}});
}

void photos_open_menu(int op) {
    g_photos_tab.menu_op = op;
    const bool blocked = photos_ops_blocked();
    const uint8_t* history = photos_history_ptr();
    const bool can = !blocked && history != nullptr &&
                     g_shots.file.can_reset(static_cast<uint32_t>(op), history);
    std::string detail;
    if (blocked) {
        detail = photos_block_detail();
    } else if (can) {
        const size_t photos = g_shots.file.photos_for(static_cast<uint32_t>(op)).size();
        const std::string count = std::to_string(photos);
        detail = photos == 1 ? trf("{0} foto", {count}) : trf("{0} fotos", {count});
    } else {
        detail = g_shots.file.reset_error(static_cast<uint32_t>(op));
        if (detail.empty()) detail = tr("nada que reiniciar");
    }
    const bool undo = !blocked && photos_can_undo();
    ui::menu_open(g_menu, MenuFeature, photo_op_name(op),
                  {{tr("Reiniciar reto…"), detail, 1, can},
                   {tr("Deshacer todos los reinicios"),
                    blocked ? photos_block_detail()
                            : (undo ? tr("SCSHDAT e historial") : tr("nada que deshacer")),
                    4, undo}});
}

void photos_menu_choice(int id) {
    const int op = g_photos_tab.menu_op;
    if (id == 1) {
        if (op > 0 && !photos_ops_blocked()) photos_open_confirm(op);
        else g_menu.active = false;
        return;
    }
    g_menu.active = false;
    if (photos_ops_blocked()) return;
    if (id == 3 && op > 0) photos_apply_reset(op);
    else if (id == 4) photos_undo_resets();
}

// ----------------------------------------------------------------- drawing

// One texture, cached by op id. Called from the draw of the selected op; a
// cached failure (texture_op set, texture null) is not retried every frame.
void photos_update_texture(int op, int max_w, int max_h) {
    if (op <= 0) {
        photos_drop_texture();
        return;
    }
    if (g_photos_tab.texture_op == op) return;
    photos_drop_texture();
    g_photos_tab.texture_op = op;
    if (!g_shots.file.loaded()) return;
    size_t size = 0;
    const uint8_t* jpeg = g_shots.file.preview(static_cast<uint32_t>(op), size);
    if (!jpeg || size == 0) return;
    SDL_Texture* texture = nullptr;
    int width = 0, height = 0;
    if (!photos_decode_jpeg(jpeg, size, max_w, max_h, texture, width, height) || !texture) {
        log_printf("photos preview FAILED op=%d (%zu bytes)", op, size);
        return;
    }
    g_photos_tab.texture = texture;
    g_photos_tab.texture_w = width;
    g_photos_tab.texture_h = height;
}

const std::vector<std::string>& photos_subtab_labels();
std::vector<std::string> photos_subtab_labels_tr();
void photos_draw_subtabs(int top);

void photos_draw_ops(int top, int height) {
    const int list_x = 30;
    const int list_w = 620;
    int list_top = top + 34;

    const int count = static_cast<int>(g_photos_tab.ops.size());
    int completed = 0;
    for (int op : g_photos_tab.ops)
        if (photos_completed(op)) ++completed;
    photos_draw_subtabs(top);
    draw_fit(g.fonts.small, 44, top + 8, kWidth - 100 - subtabs_width(photos_subtab_labels_tr()),
             kSoft, trf("Retos de foto  ·  {0} de {1} completados",
                        {std::to_string(completed), std::to_string(count)}));

    // Red banner right under the header while a partial save (or an unknown
    // SCSHDAT state) keeps every reset disabled. It stays visible even when the
    // file could not be loaded, since that is exactly when it matters.
    if (photos_ops_blocked()) {
        const int banner_w = kWidth - 60;
        const std::vector<Line> lines =
            wrap_lines({Line{photos_block_banner(), kInk}}, g.fonts.small, banner_w - 32);
        const int banner_h = 14 + static_cast<int>(lines.size()) * 22;
        fill_rect(list_x, list_top, banner_w, banner_h, SDL_Color{0x4A, 0x12, 0x1C, 0xFF});
        stroke_rect(list_x, list_top, banner_w, banner_h, kBad);
        int y = list_top + 7;
        for (const Line& line : lines) {
            draw_text(g.fonts.small, list_x + 16, y, kInk, line.text);
            y += 22;
        }
        list_top += banner_h + 8;
    }

    const int list_h = top + height - 6 - list_top;
    const int visible = std::max(1, list_h / kRowHeight);
    g_geom[LFeat] = Geom{visible, kRowHeight};

    if (!g_shots.file.loaded()) {
        if (g_shots.file.reopen_required()) {
            // The pair on disk is fine, but the photos could not be rebuilt in
            // memory: only reopening the whole save (not just this file) helps.
            draw_text(g.fonts.body, 44, list_top + 8, kBad,
                      tr("SCSHDAT.BIN restaurado en disco"));
            const std::vector<Line> lines = wrap_lines(
                {Line{tr("La pareja CMNDAT/SCSHDAT quedó verificada, pero el editor no pudo "
                         "recargar las fotos en memoria."),
                      kSoft},
                 Line{tr("Cierra PokoEdit y vuelve a abrir el save completo; no se guarda "
                         "nada hasta entonces."),
                      kDim}},
                g.fonts.small, kWidth - 100);
            int y = list_top + 42;
            for (const Line& line : lines) {
                draw_text(g.fonts.small, 44, y, line.color, line.text);
                y += 24;
            }
        } else if (g_shots.tried) {
            draw_text(g.fonts.body, 44, list_top + 8, kBad, tr("No se pudo cargar SCSHDAT.BIN"));
            const std::vector<Line> lines = wrap_lines(
                {Line{g_shots.error, kSoft},
                 Line{tr("Pulsa A para reintentar. Marcos y filtros (→) no necesitan este "
                         "fichero."),
                      kDim}},
                g.fonts.small, kWidth - 100);
            int y = list_top + 42;
            for (const Line& line : lines) {
                draw_text(g.fonts.small, 44, y, line.color, line.text);
                y += 24;
            }
        } else {
            draw_text(g.fonts.body, 44, list_top + 8, kDim, tr("Pulsa A para cargar las fotos."));
        }
        return;
    }
    photos_warn_once();
    ui::nav_fit(g_photos_tab.ops_nav, count, visible);

    for (int row = 0; row < visible; ++row) {
        const int index = g_photos_tab.ops_nav.scroll + row;
        if (index >= count) break;
        const int op = g_photos_tab.ops[index];
        const int y = list_top + row * kRowHeight;
        const bool selected = index == g_photos_tab.ops_nav.selected;
        const bool done = photos_completed(op);
        const size_t photos = g_shots.file.photos_for(static_cast<uint32_t>(op)).size();
        const std::string photo_count = std::to_string(photos);
        draw_row_bg(list_x, y + 1, list_w, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        draw_fit(g.fonts.body, 44, y + 8, 296, selected ? kInk : kSoft, photo_op_name(op));
        if (photos_op_changed(op)) draw_text(g.fonts.small, 344, y + 13, kWarn, "•");
        draw_text(g.fonts.small, 360, y + 13, done ? kGood : kDim,
                  done ? tr("Completado") : tr("Pendiente"));
        draw_right(g.fonts.small, list_x + list_w - 14, y + 13, kSoft,
                   photos == 1 ? trf("{0} foto", {photo_count})
                               : trf("{0} fotos", {photo_count}));
        add_hit(list_x, y + 1, list_w, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
    draw_list_scrollbar(list_x + list_w + 4, list_top, visible * kRowHeight, count, visible,
                        g_photos_tab.ops_nav.scroll);

    // Right panel: op name, state and the preview.
    const int dx = list_x + list_w + 16;
    const int dw = kWidth - 30 - dx;
    fill_rect(dx, list_top, dw, list_h, kDeep);
    stroke_rect(dx, list_top, dw, list_h, kDeck);
    const int op = photos_selected_op();
    if (op <= 0) {
        photos_drop_texture();
        draw_text(g.fonts.small, dx + 16, list_top + 14, kDim,
                  count == 0 ? tr("Sin retos públicos.") : tr("Selecciona un reto."));
        return;
    }
    const int ix = dx + 16;
    const int iw = dw - 32;
    const bool done = photos_completed(op);
    const size_t photos = g_shots.file.photos_for(static_cast<uint32_t>(op)).size();
    const std::string photo_count = std::to_string(photos);
    draw_fit(g.fonts.body, ix, list_top + 10, iw, kInk, photo_op_name(op));
    draw_fit(g.fonts.small, ix, list_top + 40, iw, done ? kGood : kSoft,
             trf("Reto {0}  ·  {1}  ·  {2}",
                 {std::to_string(op), done ? tr("Completado") : tr("Pendiente"),
                  photos == 1 ? trf("{0} foto", {photo_count})
                              : trf("{0} fotos", {photo_count})}));

    const int iy = list_top + 64;
    const int ih = std::max(60, list_top + list_h - 74 - iy);
    fill_rect(ix, iy, iw, ih, kWell);
    photos_update_texture(op, iw, ih);
    if (g_photos_tab.texture && g_photos_tab.texture_w > 0 && g_photos_tab.texture_h > 0) {
        int draw_w = iw;
        int draw_h = iw * g_photos_tab.texture_h / g_photos_tab.texture_w;
        if (draw_h > ih) {
            draw_h = ih;
            draw_w = ih * g_photos_tab.texture_w / g_photos_tab.texture_h;
        }
        const int px = ix + (iw - draw_w) / 2;
        const int py = iy + (ih - draw_h) / 2;
        SDL_Rect dst{px, py, draw_w, draw_h};
        SDL_RenderCopy(g.renderer, g_photos_tab.texture, nullptr, &dst);
        stroke_rect(px, py, draw_w, draw_h, kDeck);
    } else {
        const std::string label = photos == 0 ? tr("Sin foto") : tr("Vista previa no disponible");
        draw_text(g.fonts.body, ix + (iw - text_width(g.fonts.body, label)) / 2, iy + ih / 2 - 12,
                  kDim, label);
    }

    const std::vector<Line> note = wrap_lines(
        {Line{tr("Reiniciar borra las fotos del reto en SCSHDAT.BIN y su historial en CMNDAT.BIN "
                 "al guardar. Cierra el juego antes de guardar."),
              kDim}},
        g.fonts.small, iw);
    int ny = list_top + list_h - 12 - static_cast<int>(note.size()) * 20;
    for (size_t i = 0; i < note.size() && i < 3; ++i)
        draw_text(g.fonts.small, ix, ny + static_cast<int>(i) * 20, note[i].color, note[i].text);
}

void photos_draw_styles(int top, int height);

const std::vector<std::string>& photos_subtab_labels() {
    static const std::vector<std::string> labels{TR_NOOP("Retos de foto"),
                                                 TR_NOOP("Marcos y filtros")};
    return labels;
}

// The same labels translated where they are drawn (the language may change).
std::vector<std::string> photos_subtab_labels_tr() {
    std::vector<std::string> labels;
    for (const std::string& label : photos_subtab_labels()) labels.push_back(tr(label));
    return labels;
}

// The two views as segments, right-aligned on the header line.
void photos_draw_subtabs(int top) {
    const std::vector<std::string> labels = photos_subtab_labels_tr();
    draw_subtabs(kWidth - 36 - subtabs_width(labels), top + 2, 28, labels, g_photos_tab.view);
}

void photos_draw_styles(int top, int height) {
    const int count = static_cast<int>(g_photos_tab.styles.size());
    const int list_top = top + 58;
    const int list_h = top + height - 6 - list_top;
    const int visible = std::max(1, list_h / kRowHeight);
    g_geom[LFeat] = Geom{visible, kRowHeight};
    photos_draw_subtabs(top);
    draw_fit(g.fonts.small, 44, top + 8, kWidth - 100 - subtabs_width(photos_subtab_labels_tr()),
             kSoft, trf("Marcos y filtros  ·  {0} estilos  ·  solo lectura",
                        {std::to_string(count)}));
    draw_text(g.fonts.small, 44, top + 32, kDim,
              tr("PokoHex tampoco los desbloquea: aquí solo se muestra si el save los tiene."));
    ui::nav_fit(g_photos_tab.styles_nav, count, visible);

    for (int row = 0; row < visible; ++row) {
        const int index = g_photos_tab.styles_nav.scroll + row;
        if (index >= count) break;
        const PhotosStyleRow& style = g_photos_tab.styles[index];
        const int y = list_top + row * kRowHeight;
        const bool selected = index == g_photos_tab.styles_nav.selected;
        draw_row_bg(30, y + 1, kWidth - 64, kRowHeight - 2, selected, SDL_Color{0, 0, 0, 0});
        if (style.filter && (index == 0 || !g_photos_tab.styles[index - 1].filter))
            fill_rect(30, y, kWidth - 64, 3, kCyan);
        draw_text(g.fonts.small, 44, y + 13, kDim,
                  style.filter ? tr("Filtro") : tr("Marco"));
        draw_fit(g.fonts.body, 140, y + 8, kWidth - 400, selected ? kInk : kSoft,
                 photo_style_name(style.index, style.filter));
        bool unlocked = false;
        features::photo_style_unlocked(g_editor.save.payload(), save_version(), style.index,
                                       style.filter, unlocked);
        draw_right(g.fonts.small, kWidth - 50, y + 13, unlocked ? kGood : kDim,
                   unlocked ? tr("Desbloqueado") : tr("Bloqueado"));
        add_hit(30, y + 1, kWidth - 64, kRowHeight - 2, HitRow, LFeat, index, 0);
    }
    draw_list_scrollbar(kWidth - 36, list_top, visible * kRowHeight, count, visible,
                        g_photos_tab.styles_nav.scroll);
}

// ---------------------------------------------------------------- contract

void photos_reset() {
    photos_drop_texture();
    g_photos_tab = PhotosTabState{};
}

// photo.cpp knows both SCSHDAT layouts: 2.0.1 (187 entries of 26 B) and 3.0.0
// (two banks of 187 + 135 records of 234 B, with decoration preserved). 1.0.4 has no
// photo tab.
bool photos_supported() {
    return save_version() == features::kVersion201 || save_version() == features::kVersion300;
}

void photos_enter() {
    if (!photos_supported()) return;
    photos_build_lists();
    photos_sync_state();
    if (!feature_tabs_usable()) return;
    if (g_photos_tab.view == kPhotosOps) photos_ensure_shots();
}

void photos_draw(int top, int height) {
    if (!photos_supported()) {
        draw_fit(g.fonts.body, 44, top + 20, kWidth - 100, kDim,
                 tr("La pestaña Fotos necesita un save 2.0.1 o 3.0.0."));
        return;
    }
    if (!feature_tabs_usable()) {
        draw_fit(g.fonts.body, 44, top + 20, kWidth - 100, kDim,
                 tr("Las fotos necesitan un save 2.0.1 o 3.0.0 y los datos del juego."));
        return;
    }
    if (g_photos_tab.styles.empty() && g_photos_tab.ops.empty()) photos_build_lists();
    photos_sync_state();
    if (g_photos_tab.view == kPhotosOps) photos_draw_ops(top, height);
    else photos_draw_styles(top, height);
}

void photos_hints(std::vector<Hint>& hints) {
    if (!photos_supported() || !feature_tabs_usable()) return;
    if (g_photos_tab.view == kPhotosStyles) {
        hints.push_back({0, arrows_lr(), tr("retos de foto")});
        hints.push_back({0, arrows_ud(), tr("mover")});
        hints.push_back({0, "L/R", tr("página")});
        return;
    }
    if (g_shots.file.loaded()) hints.push_back({kA, "A", tr("opciones")});
    else if (g_shots.file.reopen_required())
        hints.push_back({0, "", tr("reabre el save completo")});
    else if (g_shots.tried) hints.push_back({kA, "A", tr("reintentar")});
    else hints.push_back({kA, "A", tr("cargar")});
    hints.push_back({0, arrows_lr(), tr("marcos y filtros")});
    hints.push_back({0, arrows_ud(), tr("mover")});
    hints.push_back({0, "L/R", tr("página")});
}

void photos_input(uint64_t down, uint64_t pressed, uint32_t now, const ui::Repeater& rep) {
    (void)now;
    (void)rep;
    if (!photos_supported() || !feature_tabs_usable()) return;
    photos_sync_state();
    // ←/→, Y or a tap on a segment of the header.
    int view = g_photos_tab.view;
    if (subtab_input(down, pressed, 2, view)) {
        if (view != g_photos_tab.view) {
            g_photos_tab.view = view;
            if (view == kPhotosStyles) photos_drop_texture();
            else photos_ensure_shots();
        }
        return;
    }
    const int page = std::max(1, g_geom[LFeat].visible - 1);
    if (g_photos_tab.view == kPhotosStyles) {
        const int count = static_cast<int>(g_photos_tab.styles.size());
        if (down & kUp) ui::nav_move(g_photos_tab.styles_nav, count, -1, pressed & kUp);
        else if (down & kDown) ui::nav_move(g_photos_tab.styles_nav, count, 1, pressed & kDown);
        else if (down & kL) ui::nav_move(g_photos_tab.styles_nav, count, -page, false);
        else if (down & kR) ui::nav_move(g_photos_tab.styles_nav, count, page, false);
        return;
    }
    if (!g_shots.file.loaded()) {
        if (g_shots.file.reopen_required()) return;
        if (down & kA) photos_ensure_shots(true);
        return;
    }
    const int count = static_cast<int>(g_photos_tab.ops.size());
    if (down & kUp) ui::nav_move(g_photos_tab.ops_nav, count, -1, pressed & kUp);
    else if (down & kDown) ui::nav_move(g_photos_tab.ops_nav, count, 1, pressed & kDown);
    else if (down & kL) ui::nav_move(g_photos_tab.ops_nav, count, -page, false);
    else if (down & kR) ui::nav_move(g_photos_tab.ops_nav, count, page, false);
    else if (down & kA) {
        const int op = photos_selected_op();
        if (op > 0) photos_open_menu(op);
    }
}

bool photos_back() {
    if (g_photos_tab.view != kPhotosStyles) return false;
    // B only leaves the read-only sub-view; the ops view is the tab itself.
    g_photos_tab.view = kPhotosOps;
    return true;
}

ui::ListNav* photos_nav(int list, int& count) {
    count = 0;
    if (list != LFeat) return nullptr;
    if (g_photos_tab.view == kPhotosStyles) {
        count = static_cast<int>(g_photos_tab.styles.size());
        return &g_photos_tab.styles_nav;
    }
    count = static_cast<int>(g_photos_tab.ops.size());
    return &g_photos_tab.ops_nav;
}
