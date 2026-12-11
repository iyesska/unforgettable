#include "test_framework.h"

#include "core/text/localization.h"

using namespace uf::core;

namespace {

struct LanguageScope {
    LanguageScope() { set_language(Language::English); }
    ~LanguageScope() { set_language(Language::English); }
};

} // namespace

UF_TEST(localization_language_ids) {
    Language language = Language::System;
    UF_CHECK(language_from_id(L"system", language));
    UF_CHECK(language == Language::System);
    UF_CHECK(language_from_id(L"en", language));
    UF_CHECK(language == Language::English);
    UF_CHECK(language_from_id(L"es", language));
    UF_CHECK(language == Language::Spanish);
    UF_CHECK(!language_from_id(L"fr", language));
    UF_CHECK(language_id(Language::Spanish) == L"es");
}

UF_TEST(localization_english_passthrough) {
    LanguageScope scope;
    UF_CHECK(tr(L"Open folder") == L"Open folder");
    UF_CHECK(tr(L"Nothing to undo.") == L"Nothing to undo.");
}

UF_TEST(localization_spanish_strings) {
    LanguageScope scope;
    set_language(Language::Spanish);
    UF_CHECK(tr(L"Open folder") == L"Abrir carpeta");
    UF_CHECK(tr(L"Quick Look") == L"Vista rápida");
    UF_CHECK(tr(L"LAYOUT") == L"DISEÑO");
    UF_CHECK(tr(L"Nothing to undo.") == L"No hay nada que deshacer.");
    UF_CHECK(tr(L"Reading folder.") == L"Leyendo la carpeta.");
    UF_CHECK(tr(L"Password-protected entries aren't supported.") ==
             L"No se admiten entradas protegidas con contraseña.");
    UF_CHECK(tr(L"The temporary folder could not be created.") ==
             L"No se pudo crear la carpeta temporal.");
    UF_CHECK(tr(L"The item could not be opened.") == L"No se pudo abrir el elemento.");
    UF_CHECK(tr(L"Not translated") == L"Not translated");
}

UF_TEST(localization_placeholders) {
    LanguageScope scope;
    set_language(Language::Spanish);
    UF_CHECK(tr(L"{} free", { L"25 GB" }) == L"25 GB libres");
    UF_CHECK(tr(L"Renamed to \"{}\".", { L"photo.png" }) ==
             L"Nombre cambiado a «photo.png».");
    UF_CHECK(tr(L"{} file", { L"XYZ" }) == L"Archivo XYZ");
}

UF_TEST(localization_count_messages) {
    LanguageScope scope;
    UF_CHECK(count_message(1, L"1 item copied.", L"{} items copied.") == L"1 item copied.");
    UF_CHECK(count_message(3, L"1 item copied.", L"{} items copied.") ==
             L"3 items copied.");
    set_language(Language::Spanish);
    UF_CHECK(count_message(1, L"1 item copied.", L"{} items copied.") ==
             L"Se copió 1 elemento.");
    UF_CHECK(count_message(3, L"1 item copied.", L"{} items copied.") ==
             L"Se copiaron 3 elementos.");
}
