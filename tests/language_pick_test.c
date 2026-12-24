/* Unit tests for games/standin/runtime/language_pick.h: the regional names and what a shorter list falls back to.
 *   clang -O2 -Wall -I games/standin/runtime tests/language_pick_test.c -o /tmp/language_pick_test && /tmp/language_pick_test
 * With -DSHORT_LIST the game takes few languages. Both lists are the test's own, so a game's list may change. */
#ifdef SHORT_LIST
#define GAME_LANGUAGES(X) X("en-GB", "") X("es", "") X("fr", "") X("zh-Hant", "") X("pt-BR", "")
#else
#define GAME_LANGUAGES(X) X("en-US", "") X("en-GB", "") X("es", "") X("es-419", "") X("fr", "") X("fr-CA", "") X("de", "") \
    X("it", "") X("nl", "") X("ja", "") X("ko", "") X("zh-Hans", "") X("zh-Hant", "")
#endif
#include <stdio.h>
#include "language_pick.h"

static int g_bad;
static void expect(const char *in, const char *want) {
    char got[16];
    language_pick(in, got);
    if (strcmp(got, want)) { printf("language_pick(%s): got \"%s\", want \"%s\"\n", in ? in : "(null)", got, want); g_bad = 1; }
}
#define X_SELF(code, name) expect(code, code);

int main(void) {
    GAME_LANGUAGES(X_SELF)
#ifdef SHORT_LIST
    expect("en-US", "en-GB"); expect("es-MX", "es"); expect("fr_CA", "fr"); expect("zh-CN", "zh-Hant"); expect("pt-PT", "pt-BR");
    expect("de-DE", "en-GB"); expect("", "en-GB"); expect(NULL, "en-GB");
#else
    expect("ES-419", "es-419"); expect("es_419", "es-419"); expect("en_gb", "en-GB"); expect("ZH-HANS", "zh-Hans");
    expect("es", "es"); expect("es_ES", "es"); expect("es-MX", "es-419"); expect("es-US", "es-419");
    expect("en", "en-US"); expect("en-CA", "en-US"); expect("en-AU", "en-GB"); expect("en-NZ", "en-GB"); expect("en-IE", "en-GB"); expect("en-ZA", "en-GB");
    expect("fr-FR", "fr"); expect("fr-BE", "fr"); expect("fr_CA", "fr-CA");
    expect("DE-AT", "de"); expect("it-IT", "it"); expect("nl-BE", "nl"); expect("ja-JP", "ja"); expect("ko-KR", "ko");
    expect("zh-CN", "zh-Hans"); expect("zh-SG", "zh-Hans"); expect("zh-TW", "zh-Hant"); expect("zh-HK", "zh-Hant"); expect("zh-MO", "zh-Hant");
    expect("zh-Hant-TW", "zh-Hant"); expect("zh-Hans-CN", "zh-Hans");
    expect("ru-RU", "en-US"); expect("pt-BR", "en-US"); expect("esp", "en-US"); expect("e", "en-US"); expect("", "en-US"); expect(NULL, "en-US");
#endif
    if (!g_bad) printf("language_pick_test: all checks passed\n");
    return g_bad;
}
