/* The nn::settings language codes, and the code nn::oe::GetDesiredLanguage answers for a system language name.
 * Which languages the game takes is GAME_LANGUAGES (game_options.h). Included by runtime/nnmisc.c. */
#ifndef LANGUAGE_PICK_H
#define LANGUAGE_PICK_H
#include <ctype.h>
#include <string.h>
#include "game_options.h"

/* [doc] nn::settings::Language values and their codes (switchbrew "Settings services"); the
 * order agrees with what nnsdk.c already uses (4 = "it"). LanguageCode is 8 chars, returned in x0. */
static const char *const g_language_codes[] = {"ja", "en-US", "fr", "de", "it", "es", "zh-CN", "ko", "nl", "pt", "ru",
                                               "zh-TW", "en-GB", "fr-CA", "es-419", "zh-Hans", "zh-Hant", "pt-BR"};

/* both compare without case, '_' as '-' (POSIX locale names) */
static int lang_ieq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = a[i] == '_' ? '-' : tolower((unsigned char)a[i]), cb = b[i] == '_' ? '-' : tolower((unsigned char)b[i]);
        if (ca != cb) return 0;
        if (!ca) return 1;
    }
    return 1;
}
static int lang_has_subtag(const char *name, const char *tag) {      /* "zh-Hant-TW" has TW */
    size_t tl = strlen(tag);
    for (const char *p = name; *p;) {
        size_t n = strcspn(p, "-_");
        if (n == tl && lang_ieq(p, tag, tl)) return 1;
        p += n; p += *p != 0;
    }
    return 0;
}
static int lang_take(const char *code, char pick[16]) {               /* 1 = the game takes this code */
#define LANG_CODE(code, name) code,
    static const char *const supported[] = {GAME_LANGUAGES(LANG_CODE)};
#undef LANG_CODE
    for (size_t i = 0; i < sizeof supported / sizeof supported[0]; i++)
        if (!code || lang_ieq(code, supported[i], (size_t)-1)) { strcpy(pick, supported[i]); return code != NULL; }
    return 0;
}

/* name = a system display language ("en-GB", "es_MX", "de-DE"), graphics.ini's `language`, or AG_LANGUAGE; pick = the
 * nearest code the game takes: the name itself, else its region's variant, else the language's other one, else the first */
static void language_pick(const char *name, char pick[16]) {
    lang_take(NULL, pick);                                            /* the list's first */
    if (!name || !name[0] || lang_take(name, pick)) return;
    if (!name[1] || (name[2] && name[2] != '-' && name[2] != '_')) return;      /* "esp": no language */
    char two[3] = {name[0], name[1], 0};
    const char *r = name + 2, *want[4] = {two, NULL, NULL, NULL};
    if (lang_ieq(two, "zh", 3)) {
        int trad = lang_has_subtag(r, "TW") || lang_has_subtag(r, "HK") || lang_has_subtag(r, "MO") || lang_has_subtag(r, "Hant");
        want[0] = trad ? "zh-Hant" : "zh-Hans"; want[1] = trad ? "zh-TW" : "zh-CN"; want[2] = trad ? "zh-Hans" : "zh-Hant"; want[3] = trad ? "zh-CN" : "zh-TW";
    } else if (lang_ieq(two, "es", 3)) {                              /* Spain, or Latin America */
        int spain = !*r || lang_has_subtag(r, "ES");
        want[0] = spain ? "es" : "es-419"; want[1] = spain ? "es-419" : "es";
    } else if (lang_ieq(two, "en", 3)) {
        int uk = lang_has_subtag(r, "GB") || lang_has_subtag(r, "AU") || lang_has_subtag(r, "NZ") || lang_has_subtag(r, "IE") || lang_has_subtag(r, "ZA");
        want[0] = uk ? "en-GB" : "en-US"; want[1] = uk ? "en-US" : "en-GB";
    } else if (lang_ieq(two, "fr", 3)) {
        int ca = lang_has_subtag(r, "CA");
        want[0] = ca ? "fr-CA" : "fr"; want[1] = ca ? "fr" : "fr-CA";
    } else if (lang_ieq(two, "pt", 3)) {
        int br = lang_has_subtag(r, "BR");
        want[0] = br ? "pt-BR" : "pt"; want[1] = br ? "pt" : "pt-BR";
    }
    for (int i = 0; i < 4 && want[i]; i++) if (lang_take(want[i], pick)) return;
}
#endif
