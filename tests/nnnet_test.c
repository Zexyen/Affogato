/* A receive with MSG_DONTWAIT on a blocking socket has to come back at once. Winsock has no such flag, so the game hung
 * there with multiplayer off (Moon River #177). If this breaks the test hangs, so run.sh stops it after 20 seconds.
 * Windows: x86_64-w64-mingw32-gcc ... -lws2_32 */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "runtime.h"
#include "hostrt.h"
#include "mp_net.h"

#define A0 (c->x[0])
#define A1 (c->x[1])
#define A2 (c->x[2])
#define A3 (c->x[3])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define P(v) ((uint64_t)(uintptr_t)(v))

static int g_errno;
static void fake_errno(Ctx *c) { RET(P(&g_errno)); }
ImportFn import_lookup(const char *name) { (void)name; return fake_errno; }
void *import_data(const char *name) { (void)name; return NULL; }
void register_imports(const ImportDef *defs, int n) { (void)defs; (void)n; }
void os_init_event(uint64_t key, int autoclear) { (void)key; (void)autoclear; }
void trace_printf(const char *fmt, ...) { (void)fmt; }
void guest_trap(const char *msg, uint64_t pc) { fprintf(stderr, "trap: %s (%llx)\n", msg, (unsigned long long)pc); abort(); }

#include "nnnet_c4a.inc"

void os_signal_event(uint64_t key) { (void)key; }

static int64_t call(ImportFn fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    static Ctx c;
    c.x[0] = a0; c.x[1] = a1; c.x[2] = a2; c.x[3] = a3; c.x[4] = a4; c.x[5] = a5;
    fn(&c);
    return (int64_t)c.x[0];
}

int main(void) {
    uint8_t addr[16] = {16, 2}, from[16], buf[32];
    uint32_t len = 16;
    call(socket_InitializeConfig, 0, 0, 0, 0, 0, 0);
    int fd = (int)call(socket_Socket, 2, SOCK_DGRAM, 0, 0, 0, 0);
    assert(fd >= 0);
    assert(call(socket_Bind, fd, P(addr), 16, 0, 0, 0) == 0);
    assert(call(socket_GetSockName, fd, P(addr), P(&len), 0, 0, 0) == 0);

    /* nothing has arrived, so it's EAGAIN and not a wait */
    g_errno = 0;
    assert(call(socket_RecvFrom, fd, P(buf), sizeof buf, SO_MSG_DONTWAIT, P(from), P(&len)) == -1 && g_errno == 11);
    g_errno = 0;
    assert(call(socket_Recv, fd, P(buf), sizeof buf, SO_MSG_DONTWAIT, 0, 0) == -1 && g_errno == 11);

    addr[4] = 127; addr[7] = 1;
    for (int i = 0; i < 2; i++) {
        assert(call(socket_SendTo, fd, P("hello"), 5, 0, P(addr), 16) == 5);
        Sleep(50);
        memset(buf, 0, sizeof buf); len = 16;
        int64_t n = i ? call(socket_Recv, fd, P(buf), sizeof buf, SO_MSG_DONTWAIT, 0, 0)
                      : call(socket_RecvFrom, fd, P(buf), sizeof buf, SO_MSG_DONTWAIT, P(from), P(&len));
        assert(n == 5 && !memcmp(buf, "hello", 5));
        if (!i) assert(len == 16 && !memcmp(from + 1, addr + 1, 7));
    }
    puts("nnnet: ok");
    return 0;
}
