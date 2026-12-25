/* The players' environment variables under the project's own prefix: SB_ROMFS counts as AG_ROMFS, the name the shared code
 * reads. Called once, first thing in main, by the game (boot.c) and the launcher; agbuild has the same (main.rs). An AG_
 * variable that is set already wins: the launcher hands the game those. */
#ifndef PROJECT_ENV_H
#define PROJECT_ENV_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "project_names.h"
#ifndef _WIN32
extern char **environ;
#endif

static void project_env(void) {
    static const char pre[] = PROJECT_ENV "_";
    if (!strcmp(pre, "AG_")) return;
#ifdef _WIN32
    if (!_environ) getenv("PATH");           /* the CRT makes the table at the first use */
    char **env = _environ;
#else
    char **env = environ;
#endif
    size_t n = 0;
    while (env && env[n]) n++;
    char **names = (char **)calloc(n + 1, sizeof *names);      /* a copy first: setting one can move the table */
    if (!names) return;
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (!strncmp(env[i], pre, sizeof pre - 1)) {
            size_t len = strlen(env[i]) + 1;
            if ((names[k] = (char *)malloc(len + 3))) { snprintf(names[k], len + 3, "AG_%s", env[i] + sizeof pre - 1); k++; }
        }
    for (size_t i = 0; i < k; i++) {
        char *eq = strchr(names[i], '=');
        if (eq) {
            *eq = 0;
            if (!getenv(names[i])) {
#ifdef _WIN32
                _putenv_s(names[i], eq + 1);
#else
                setenv(names[i], eq + 1, 0);
#endif
            }
        }
        free(names[i]);
    }
    free(names);
}
#endif
