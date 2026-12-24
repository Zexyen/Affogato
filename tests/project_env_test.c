/* runtime/project_env.h: a project's SB_X is read as AG_X, unless AG_X is set already */
#define PROJECT_H
#define PROJECT_ENV "SB"
#include "../runtime/project_env.h"
#include <assert.h>
int main(void) {
    unsetenv("AG_ROMFS"); unsetenv("AG_B"); unsetenv("AG_");
    setenv("SB_ROMFS", "/a=b", 1); setenv("SB_VOLUME", "0", 1); setenv("AG_VOLUME", "50", 1); setenv("SBX_B", "no", 1);
    project_env();
    assert(!strcmp(getenv("AG_ROMFS"), "/a=b"));
    assert(!strcmp(getenv("AG_VOLUME"), "50"));
    assert(!getenv("AG_B"));
    puts("project_env: ok");
    return 0;
}
