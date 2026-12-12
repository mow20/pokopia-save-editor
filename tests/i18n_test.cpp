// Host tests for the pure i18n module (src/i18n.cpp).
// Built and run by tests/run-i18n-tests.sh.

#include "i18n.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(condition, message)                                           \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                   \
        }                                                                   \
    } while (0)

void write_text(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
}

fs::path fresh_dir(const fs::path& root, const char* name) {
    const fs::path dir = root / name / "en";
    std::error_code ec;
    fs::remove_all(root / name, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// Two files: a lookup table and one full of escapes.
fs::path make_fixture() {
    const fs::path root = fs::temp_directory_path() / "pokoedit-i18n-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path lang = fresh_dir(root, "main");
    write_text(lang / "core.tsv",
               "# comment line\n"
               "\n"
               "Saludo\tHello\n"
               "Despedida\tGoodbye\n"
               "Borrar {0} de {1}?\tRemove {1} from {0}?\n");
    write_text(lang / "extra.tsv",
               "# escapes in both columns\n"
               "Línea\\npartida\tLine\\nbreak\n"
               "Tab\\tulado\tTab\\tbed\n"
               "Barra \\\\ aquí\tBackslash \\\\ here\n");
    return root;
}

void test_lang_helpers() {
    CHECK(i18n_lang() == Lang::En, "default language is English");
    CHECK(std::strcmp(i18n_code(Lang::Es), "es") == 0, "code es");
    CHECK(std::strcmp(i18n_code(Lang::En), "en") == 0, "code en");

    Lang lang = Lang::Es;
    CHECK(i18n_parse("en", lang) && lang == Lang::En, "parse en");
    CHECK(i18n_parse(" ES ", lang) && lang == Lang::Es, "parse es with blanks");
    CHECK(!i18n_parse("fr", lang) && lang == Lang::Es, "unknown language leaves the output");

    i18n_set_lang(Lang::En);
    CHECK(i18n_lang() == Lang::En, "set and read the language");
    i18n_set_lang(Lang::Es);
    CHECK(i18n_lang() == Lang::Es, "set and read Spanish");
}

void test_lookup(const fs::path& root) {
    std::string error;
    CHECK(i18n_load((root / "main").string(), error), "fixture loads");
    CHECK(error.empty(), "a good load leaves no error");

    i18n_set_lang(Lang::Es);
    const char* key = "Saludo";
    CHECK(std::strcmp(tr(key), "Saludo") == 0, "Spanish passes the key through");
    CHECK(tr(key) == key, "Spanish returns the same pointer");
    CHECK(tr(std::string("Saludo")) == "Saludo", "std::string overload in Spanish");

    i18n_set_lang(Lang::En);
    CHECK(std::strcmp(tr("Saludo"), "Hello") == 0, "English lookup");
    CHECK(tr(std::string("Saludo")) == "Hello", "English lookup, std::string");
    CHECK(std::strcmp(tr("No existe"), "No existe") == 0, "missing key falls back to Spanish");
    CHECK(tr("No existe") != nullptr, "fallback is never null");
    CHECK(tr(nullptr) != nullptr && tr(nullptr)[0] == '\0', "nullptr is an empty string");
}

void test_escapes(const fs::path& root) {
    std::string error;
    CHECK(i18n_load((root / "main").string(), error), "fixture with escapes loads");
    i18n_set_lang(Lang::En);
    CHECK(std::strcmp(tr("Línea\npartida"), "Line\nbreak") == 0, "\\n in both columns");
    CHECK(std::strcmp(tr("Tab\tulado"), "Tab\tbed") == 0, "\\t in both columns");
    CHECK(std::strcmp(tr("Barra \\ aquí"), "Backslash \\ here") == 0,
          "\\\\ in both columns");
    i18n_set_lang(Lang::Es);
}

void test_trf() {
    i18n_set_lang(Lang::En);
    CHECK(trf("Borrar {0} de {1}?", {"ranura 3", "la caja"}) ==
              "Remove la caja from ranura 3?",
          "English reorders the placeholders");
    i18n_set_lang(Lang::Es);
    CHECK(trf("Borrar {0} de {1}?", {"ranura 3", "la caja"}) ==
              "Borrar ranura 3 de la caja?",
          "Spanish keeps its order");

    CHECK(trf("{{0}} y {0}", {"x"}) == "{0} y x", "{{ }} are literal braces");
    CHECK(trf("Cierre }} raro", {}) == "Cierre } raro", "}} is one brace");
    CHECK(trf("Solo {3} aquí", {"a"}) == "Solo {3} aquí",
          "an index without an argument stays written");
    CHECK(trf("Sin huecos", {"x"}) == "Sin huecos", "no placeholders");
    CHECK(trf("{0}{1}", {"a", "b"}) == "ab", "adjacent placeholders");
    CHECK(trf(nullptr, {"x"}).empty(), "null format");
}

void test_number() {
    i18n_set_lang(Lang::Es);
    CHECK(i18n_number(0) == "0", "zero");
    CHECK(i18n_number(999) == "999", "no separator below a thousand");
    CHECK(i18n_number(1000) == "1.000", "Spanish thousand separator");
    CHECK(i18n_number(15700) == "15.700", "Spanish 15.700");
    CHECK(i18n_number(9999999) == "9.999.999", "Spanish millions");
    CHECK(i18n_number(-1234) == "-1.234", "Spanish negative");

    i18n_set_lang(Lang::En);
    CHECK(i18n_number(1000) == "1,000", "English thousand separator");
    CHECK(i18n_number(15700) == "15,700", "English 15,700");
    CHECK(i18n_number(9999999) == "9,999,999", "English millions");
    CHECK(i18n_number(-1234) == "-1,234", "English negative");
    i18n_set_lang(Lang::Es);
}

void test_duplicates(const fs::path& root) {
    i18n_set_lang(Lang::En);
    // The table loaded by test_lookup is still in place: keep one of its
    // pointers to prove that a reload never invalidates tr() results.
    const char* before = tr("Saludo");
    CHECK(std::strcmp(before, "Hello") == 0, "pointer before the reload");

    const fs::path same = fresh_dir(root, "dup_same");
    write_text(same / "a.tsv", "Clave\tUno\n");
    write_text(same / "b.tsv", "Clave\tUno\n");
    std::string error;
    CHECK(i18n_load((root / "dup_same").string(), error),
          "the same key twice with the same text loads");
    CHECK(error.empty(), "no error for an identical duplicate");
    CHECK(std::strcmp(tr("Clave"), "Uno") == 0, "duplicate key translated");
    CHECK(std::strcmp(before, "Hello") == 0, "an old tr() pointer survives a reload");

    const fs::path diff = fresh_dir(root, "dup_diff");
    write_text(diff / "a.tsv", "Clave\tUno\n");
    write_text(diff / "b.tsv", "Clave\tDos\n");
    error.clear();
    CHECK(!i18n_load((root / "dup_diff").string(), error),
          "the same key twice with different texts is an error");
    CHECK(error.find("duplicate") != std::string::npos, "the error says duplicate");
    CHECK(std::strcmp(tr("Clave"), "Uno") == 0, "a failed load keeps the previous table");
}

void test_malformed(const fs::path& root) {
    std::string error;
    const fs::path no_tab = fresh_dir(root, "no_tab");
    write_text(no_tab / "a.tsv", "# header\nSinTabulador\n");
    CHECK(!i18n_load((root / "no_tab").string(), error), "a line without a tab fails");
    CHECK(error.find("a.tsv:2") != std::string::npos, "the error carries file:line");
    CHECK(error.find("tab") != std::string::npos, "the error mentions the tab");

    const fs::path empty_column = fresh_dir(root, "empty_column");
    write_text(empty_column / "a.tsv", "Clave\t\n");
    error.clear();
    CHECK(!i18n_load((root / "empty_column").string(), error), "an empty column fails");
    CHECK(error.find("a.tsv:1") != std::string::npos, "the error carries file:line");
    CHECK(error.find("empty") != std::string::npos, "the error says empty column");

    const fs::path empty_key = fresh_dir(root, "empty_key");
    write_text(empty_key / "a.tsv", "\tHello\n");
    error.clear();
    CHECK(!i18n_load((root / "empty_key").string(), error), "an empty Spanish key fails");
}

void test_missing(const fs::path& root) {
    i18n_set_lang(Lang::En);
    std::string error;
    CHECK(!i18n_load("no-such-pokopia-lang-dir", error), "a missing dir fails");
    CHECK(!error.empty(), "a missing dir reports an error");
    CHECK(i18n_lang() == Lang::En, "language unchanged by a failed load");
    CHECK(std::strcmp(tr("Clave"), "Uno") == 0, "the table is untouched");

    const fs::path empty = root / "empty" / "en";
    std::error_code ec;
    fs::create_directories(empty, ec);
    error.clear();
    CHECK(!i18n_load((root / "empty").string(), error),
          "a directory without *.tsv files fails");
    CHECK(error.find("tsv") != std::string::npos, "the error mentions the files");
}

}  // namespace

int main() {
    const fs::path root = make_fixture();
    test_lang_helpers();
    test_lookup(root);
    test_escapes(root);
    test_trf();
    test_number();
    test_duplicates(root);
    test_malformed(root);
    test_missing(root);
    std::error_code ec;
    fs::remove_all(root, ec);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d i18n test(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all i18n tests passed\n");
    return 0;
}
