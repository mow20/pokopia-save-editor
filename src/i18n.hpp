#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>

// Minimal UI translation layer. The source language is Spanish: every string
// in the code is written in Spanish and is also the lookup key. English comes
// from romfs/lang/en/*.tsv, one "<spanish>\t<english>" pair per line.
//
// Pure C++17: no SDL, no libnx, so the host tests build it as-is. All the
// state lives in i18n.cpp; the console loads the table once at startup and a
// failed load simply leaves the UI in Spanish.

enum class Lang { Es, En };

// Current language (Spanish until i18n_set_lang says otherwise).
Lang i18n_lang();
void i18n_set_lang(Lang lang);

// "es" / "en" (the romfs subdirectory name).
const char* i18n_code(Lang lang);

// "es"/"en" in any case, around optional blanks: true and writes out. Any
// other text returns false and leaves out untouched.
bool i18n_parse(const std::string& text, Lang& out);

// Loads every *.tsv file under <dir>/en/ ("romfs:/lang" on the console,
// "romfs/lang" in the tests). '#' comment lines and blank lines are skipped;
// both columns may use \n, \t and \\ escapes. A line without a tab or with an
// empty column, a Spanish key with two different English texts, a missing
// directory or a directory without *.tsv files are errors and leave the
// previous table untouched. The table only affects Lang::En.
bool i18n_load(const std::string& dir, std::string& error);

// Spanish key -> English when the language is En and the key was loaded,
// else the argument unchanged. A translated pointer stays valid for the whole
// program lifetime (also across i18n_load calls); the fallback IS the argument,
// so it lives only as long as the caller's text. Use tr(std::string) for keys
// built at run time.
const char* tr(const char* es);
std::string tr(const std::string& es);

// Translates a Spanish format ("Borrar {0} de {1}?") and then replaces {N}
// with args[N]. "{{" and "}}" produce a literal brace; an index without an
// argument is kept as written ("{2}"). English may reorder the placeholders.
std::string trf(const char* es_fmt, std::initializer_list<std::string> args);

// 15700 -> "15.700" (Spanish) / "15,700" (English). Negative keeps the sign.
std::string i18n_number(int64_t value);

// Marks a Spanish literal as a translation key without translating it now:
// for static tables built before the language is known. Translate it with
// tr() where it is shown. tools/check_i18n.py collects these keys too.
#define TR_NOOP(es) (es)

// Switches the language for one scope and restores it on exit. For text that
// must not depend on the UI language, such as the backup manifest written
// into a ZIP. Single-threaded use only (the language is a global).
class I18nLangScope {
public:
    explicit I18nLangScope(Lang lang) : saved_(i18n_lang()) { i18n_set_lang(lang); }
    ~I18nLangScope() { i18n_set_lang(saved_); }
    I18nLangScope(const I18nLangScope&) = delete;
    I18nLangScope& operator=(const I18nLangScope&) = delete;

private:
    Lang saved_;
};
