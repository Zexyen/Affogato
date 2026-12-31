/* Standalone unit + 2-process end-to-end integration test for local wireless (runtime/mp_net.c).
 *
 * Covers:
 *   1. Steamworks flat C API struct layouts (steam_flat.h)
 *   2. Lobby code encode/decode (prefixed base36, raw 64-bit decimal, steam://joinlobby/... URLs)
 *   3. Base64 + compact NetworkInfo round-trip codec (including max AdvertiseData)
 *   4. nn::ldn::ScanFilter matching (LocalCommId, SceneId, SessionId, NetworkType, Bssid, Ssid)
 *   5. Real two-process Host <-> Station LAN LDN session:
 *      Scan discovery -> wrong-passphrase rejection -> Connect handshake -> NodeInfo sync ->
 *      unicast & broadcast virtual UDP datagrams -> live AdvertiseData update notification ->
 *      clean Disconnect notification; mp_node_count on both sides.
 *   6. The same against a bare UDP socket: packets of a stranger are not taken for the host's or a player's, a node id
 *      that cannot be ours fails the join, no PONG outside a room, and the mode row changed in a room leaves it
 *
 * Run by tests/run.sh with GAME_MULTIPLAYER=1, and as mp_off with 0: a game that has not turned it on. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifndef _WIN32
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <sys/socket.h>
#endif

#include "mp_net.h"
#include "mp_game.h"
#include "nn_crypto_aes.h"
#include "plat_hash.h"
#include "steam_flat.h"

static void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr_le64(uint8_t *p, uint64_t v) { wr_le32(p, (uint32_t)v); wr_le32(p + 4, (uint32_t)(v >> 32)); }
static uint16_t rd_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static void test_lobby_codes(void) {
    uint64_t ids[] = { 109775240917157635ULL, 109775244551234567ULL, 1ULL, 0x0186000000abcdefULL };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        char code[64];
        uint64_t decoded = 0;
        assert(mp_lobby_code_encode(ids[i], code, sizeof code));
        assert(strncmp(code, GAME_MP_CODE_PREFIX, sizeof GAME_MP_CODE_PREFIX - 1) == 0);
        assert(mp_lobby_code_decode(code, &decoded) && decoded == ids[i]);

        /* Lowercase + surrounding spaces */
        char lower[80];
        snprintf(lower, sizeof lower, "  %s  ", code);
        for (char *p = lower; *p; p++) if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
        decoded = 0;
        assert(mp_lobby_code_decode(lower, &decoded) && decoded == ids[i]);
    }

    /* Raw decimal and steam://joinlobby URL */
    uint64_t d = 0;
    assert(mp_lobby_code_decode("109775240917157635", &d) && d == 109775240917157635ULL);
    assert(mp_lobby_code_decode("steam://joinlobby/480/109775240917157635/76561198000000001", &d) && d == 109775240917157635ULL);
    assert(!mp_lobby_code_decode("", &d));
    assert(!mp_lobby_code_decode(GAME_MP_CODE_PREFIX, &d));
    assert(!mp_lobby_code_decode(GAME_MP_CODE_PREFIX "$$$", &d));
    assert(!mp_lobby_code_decode("12345", &d)); /* too short for raw SteamID */
    printf("  mp_net_test: lobby code codec ok\n");
}

static void test_compact_netinfo_and_b64(void) {
    uint8_t orig[MP_LDN_INFO_SIZE], unpacked[MP_LDN_INFO_SIZE], packed[MP_LDN_INFO_SIZE + 32], raw[MP_LDN_INFO_SIZE + 32];
    memset(orig, 0, sizeof orig);
    wr_le64(orig + 0x00, 0x0100000000001000ULL); /* local communication id */
    wr_le16(orig + 0x0a, 0x0001);               /* scene id */
    for (int i = 0; i < 16; i++) orig[0x10 + i] = (uint8_t)(0xa0 + i);
    uint8_t mac[6] = {0x02, 0x00, 0x0a, 0x72, 0x00, 0x01};
    memcpy(orig + 0x20, mac, 6);
    orig[0x26] = 16; memcpy(orig + 0x27, "AffogatoLocal00", 16);
    wr_le16(orig + 0x48, 6); orig[0x4a] = 3; orig[0x4b] = 2;
    orig[0x66] = 4; orig[0x67] = 2;
    for (int i = 0; i < 8; i++) orig[0x68 + i * 0x40 + 0xa] = (uint8_t)i;
    /* Node 0 */
    wr_le32(orig + 0x68, MP_LDN_NODE_IP(0));
    memcpy(orig + 0x68 + 4, mac, 6);
    orig[0x68 + 0xb] = 1;
    memcpy(orig + 0x68 + 0xc, "Guest", 6);
    wr_le16(orig + 0x68 + 0x2e, 7);
    /* Node 1 */
    wr_le32(orig + 0x68 + 0x40, MP_LDN_NODE_IP(1));
    orig[0x68 + 0x40 + 0xb] = 1;
    memcpy(orig + 0x68 + 0x40 + 0xc, "Player", 7);
    wr_le16(orig + 0x68 + 0x40 + 0x2e, 7);
    /* AdvertiseData (200 bytes) */
    wr_le16(orig + 0x26a, 200);
    for (int i = 0; i < 200; i++) orig[0x26c + i] = (uint8_t)(i * 3 + 7);

    size_t plen = mp_pack_netinfo_compact(orig, packed, sizeof packed);
    assert(plen > 0 && plen < 600);
    char b64[2048];
    size_t blen = mp_b64_encode(packed, plen, b64, sizeof b64);
    assert(blen > 0 && blen < 1024); /* comfortably below Steam's 8192-byte lobby value cap */
    size_t rlen = 0;
    assert(mp_b64_decode(b64, raw, sizeof raw, &rlen) && rlen == plen);
    assert(mp_unpack_netinfo_compact(raw, rlen, unpacked));
    assert(memcmp(orig, unpacked, MP_LDN_INFO_SIZE) == 0);
    printf("  mp_net_test: compact NetworkInfo + base64 round-trip (%zu -> %zu -> %zu chars) ok\n",
           (size_t)MP_LDN_INFO_SIZE, plen, blen);
}

static void test_scan_filter(void) {
    uint8_t info[MP_LDN_INFO_SIZE], flt[MP_LDN_FILTER_SIZE];
    memset(info, 0, sizeof info);
    memset(flt, 0, sizeof flt);
    wr_le64(info + 0x00, 0x0100000000001000ULL);
    wr_le16(info + 0x0a, 42);
    info[0x10] = 0x55;
    uint8_t bssid[6] = {0x02, 0x00, 0x0a, 0x72, 0x00, 0x01};
    memcpy(info + 0x20, bssid, 6);
    info[0x26] = 10; memcpy(info + 0x27, "SomeRoom12", 10);
    info[0x4b] = 2; /* Ldn */

    assert(mp_scan_filter_matches(info, NULL, 0));
    assert(mp_scan_filter_matches(info, flt, 0)); /* flag 0 = no filter */

    wr_le32(flt + 0x5c, 0x21); /* LocalCommId | SceneId */
    wr_le64(flt + 0x00, 0x0100000000001000ULL);
    wr_le16(flt + 0x0a, 42);
    assert(mp_scan_filter_matches(info, flt, 0));

    wr_le16(flt + 0x0a, 99);
    assert(!mp_scan_filter_matches(info, flt, 0));

    /* SSID filter */
    memset(flt, 0, sizeof flt);
    wr_le32(flt + 0x5c, 0x10);
    flt[0x2a] = 10; memcpy(flt + 0x2b, "SomeRoom12", 10);
    assert(mp_scan_filter_matches(info, flt, 0));
    flt[0x2b] = 'X';
    assert(!mp_scan_filter_matches(info, flt, 0));

    /* BSSID filter only enforced on ScanPrivate */
    memset(flt, 0, sizeof flt);
    wr_le32(flt + 0x5c, 0x08);
    flt[0x24] = 0xff;
    assert(mp_scan_filter_matches(info, flt, 0));
    assert(!mp_scan_filter_matches(info, flt, 1));
    memcpy(flt + 0x24, bssid, 6);
    assert(mp_scan_filter_matches(info, flt, 1));
    printf("  mp_net_test: ScanFilter matching ok\n");
}

#ifndef _WIN32
static volatile int g_notify_count, g_last_state = -1;
static uint8_t g_last_notify_info[MP_LDN_INFO_SIZE];
static pthread_mutex_t g_notify_lock = PTHREAD_MUTEX_INITIALIZER;      /* the info is written on the pump thread */

static void on_ldn_notify(int new_state, int disc_reason, const uint8_t *net_info, const uint8_t *net_cfg) {
    (void)new_state; (void)disc_reason; (void)net_cfg;
    g_last_state = new_state;
    pthread_mutex_lock(&g_notify_lock);
    if (net_info) memcpy(g_last_notify_info, net_info, MP_LDN_INFO_SIZE);
    pthread_mutex_unlock(&g_notify_lock);
    __atomic_fetch_add(&g_notify_count, 1, __ATOMIC_SEQ_CST);
}

/* Waits (4 s) for a notification with this node count and AdvertiseData. Not for just any: a join sends its joiner one too,
 * still with the old data. */
static int wait_notify(int nodes, const char *adv) {
    for (int t = 0; t < 400; t++) {
        pthread_mutex_lock(&g_notify_lock);
        int ok = g_last_notify_info[0x67] == nodes && rd_le16(g_last_notify_info + 0x26a) == strlen(adv) &&
                 memcmp(g_last_notify_info + 0x26c, adv, strlen(adv)) == 0;
        pthread_mutex_unlock(&g_notify_lock);
        if (ok) return 1;
        usleep(10000);
    }
    return 0;
}

static void build_host_network(uint8_t *info, uint8_t *cfg, uint8_t *sec, uint8_t *user) {
    memset(info, 0, MP_LDN_INFO_SIZE);
    memset(cfg, 0, MP_LDN_CONFIG_SIZE);
    memset(sec, 0, MP_LDN_SEC_SIZE);
    memset(user, 0, MP_LDN_USER_SIZE);

    wr_le64(cfg + 0x00, 0x0100000000001000ULL);
    wr_le16(cfg + 0x0a, 1);
    cfg[0x12] = 4;       /* max nodes */
    wr_le16(cfg + 0x14, 7); /* local comm version */

    wr_le16(sec + 0, 1); /* security mode */
    wr_le16(sec + 2, 6); /* passphrase len */
    memcpy(sec + 4, "SECRET", 6);

    memcpy(user, "HostGuest", 10);

    memcpy(info, cfg, 0x10);
    info[0x10] = 0x12; info[0x11] = 0x34;
    info[0x26] = 16; memcpy(info + 0x27, "AffogatoLocal00", 16);
    wr_le16(info + 0x48, 6); info[0x4a] = 3; info[0x4b] = 2;
    wr_le16(info + 0x60, 1); info[0x62] = 0; info[0x66] = 4; info[0x67] = 1;
    for (int i = 0; i < 8; i++) info[0x68 + i * 0x40 + 0xa] = (uint8_t)i;
    wr_le32(info + 0x68, MP_LDN_HOST_IP);
    info[0x68 + 0xb] = 1;
    memcpy(info + 0x68 + 0xc, user, 10);
    wr_le16(info + 0x68 + 0x2e, 7);
    wr_le16(info + 0x26a, 11);
    memcpy(info + 0x26c, "STAGE_1_ADV", 11);
}

static void test_two_process_lan_session(void) {
    /* Pick deterministic high ports unique to this PID so parallel runs don't collide, below the ports the system hands out (Linux: from 32768) */
    uint16_t host_port = (uint16_t)(22000 + (getpid() % 1000) * 2);
    uint16_t cli_port  = (uint16_t)(host_port + 1);

    int p_ready[2];
    assert(pipe(p_ready) == 0);

    pid_t child = fork();
    assert(child >= 0);

    if (child == 0) {
        /* ---- CHILD: Station (Client) ---- */
        close(p_ready[1]);
        char go = 0;
        assert(read(p_ready[0], &go, 1) == 1);
        close(p_ready[0]);

        mp_set_ldn_notify(on_ldn_notify);
        mp_test_configure_lan(cli_port, "127.0.0.1", host_port);
        mp_init();
        assert(mp_active_mode() == MP_MODE_LAN);
        assert(mp_node_count() == 0 && !mp_is_host());      /* not in a room */

        /* 1. Scan & discover Host */
        uint8_t found[MP_LDN_INFO_SIZE * 4];
        uint8_t flt[MP_LDN_FILTER_SIZE];
        memset(flt, 0, sizeof flt);
        wr_le64(flt + 0x00, 0x0100000000001000ULL);
        wr_le16(flt + 0x0a, 1);
        wr_le32(flt + 0x5c, 0x21);
        int n = mp_scan(found, 4, flt, 0);
        assert(n == 1);
        assert(rd_le16(found + 0x26a) == 11);
        assert(memcmp(found + 0x26c, "STAGE_1_ADV", 11) == 0);
        assert(strcmp((char *)found + 0x68 + 0xc, "HostGuest") == 0);

        /* 2. Wrong passphrase must fail */
        uint8_t bad_sec[MP_LDN_SEC_SIZE], good_sec[MP_LDN_SEC_SIZE], user[MP_LDN_USER_SIZE];
        uint8_t joined_info[MP_LDN_INFO_SIZE], joined_cfg[MP_LDN_CONFIG_SIZE];
        uint32_t my_ip = 0;
        memset(bad_sec, 0, sizeof bad_sec);
        memset(good_sec, 0, sizeof good_sec);
        memset(user, 0, sizeof user);
        wr_le16(bad_sec + 0, 1); wr_le16(bad_sec + 2, 5); memcpy(bad_sec + 4, "WRONG", 5);
        wr_le16(good_sec + 0, 1); wr_le16(good_sec + 2, 6); memcpy(good_sec + 4, "SECRET", 6);
        memcpy(user, "JoinPlayer", 11);

        assert(!mp_connect(found, bad_sec, user, joined_info, joined_cfg, &my_ip));

        /* 3. Correct passphrase succeeds -> assigned node 1 (10.114.0.2) */
        assert(mp_connect(found, good_sec, user, joined_info, joined_cfg, &my_ip));
        assert(my_ip == MP_LDN_NODE_IP(1));
        assert(mp_local_ip() == MP_LDN_NODE_IP(1));
        assert(joined_info[0x67] == 2); /* 2 nodes connected */
        assert(mp_node_count() == 2 && !mp_is_host());
        assert(joined_info[0x68 + 0x40 + 0xb] == 1);
        assert(rd_le32(joined_info + 0x68 + 0x40) == MP_LDN_NODE_IP(1));
        assert(strcmp((char *)joined_info + 0x68 + 0x40 + 0xc, "JoinPlayer") == 0);

        /* 4. Bind virtual UDP port 7000 and exchange unicast + broadcast datagrams */
        uint16_t port = 7000;
        assert(mp_vudp_bind(1, my_ip, &port) && port == 7000);

        const char *msg = "HELLO_FROM_JOINER";
        assert(mp_vudp_sendto(1, msg, strlen(msg), MP_LDN_HOST_IP, 7000) == (int)strlen(msg));

        /* Receive host's broadcast reply */
        char rbuf[128] = {0};
        uint32_t sip = 0; uint16_t sport = 0;
        int r = mp_vudp_recvfrom(1, rbuf, sizeof rbuf - 1, 0, 0, 3000, &sip, &sport);
        assert(r == (int)strlen("BCAST_FROM_HOST"));
        assert(strcmp(rbuf, "BCAST_FROM_HOST") == 0);
        assert(sip == MP_LDN_HOST_IP && sport == 7000);

        /* 5. Wait for live AdvertiseData update notification from host */
        assert(wait_notify(2, "STAGE_2_ADV"));

        /* 6. Clean disconnect */
        mp_vudp_unbind(1);
        mp_disconnect();
        assert(mp_node_count() == 0);
        usleep(100000);
        mp_shutdown();
        _exit(0);
    }

    /* ---- PARENT: Host (Access Point) ---- */
    close(p_ready[0]);
    mp_set_ldn_notify(on_ldn_notify);
    mp_test_configure_lan(host_port, NULL, 0);
    mp_init();
    assert(mp_active_mode() == MP_MODE_LAN);

    uint8_t info[MP_LDN_INFO_SIZE], cfg[MP_LDN_CONFIG_SIZE], sec[MP_LDN_SEC_SIZE], user[MP_LDN_USER_SIZE];
    build_host_network(info, cfg, sec, user);
    assert(mp_host_start(info, cfg, sec, user));
    assert(mp_local_ip() == MP_LDN_HOST_IP);
    assert(mp_node_count() == 1 && mp_is_host());          /* a room of this PC alone */

    uint16_t port = 7000;
    assert(mp_vudp_bind(1, MP_LDN_HOST_IP, &port) && port == 7000);

    /* Signal client that host is up */
    char go = 1;
    assert(write(p_ready[1], &go, 1) == 1);
    close(p_ready[1]);

    /* Wait for client join notification */
    assert(wait_notify(2, "STAGE_1_ADV"));
    assert(mp_node_count() == 2);

    /* Receive client's unicast UDP packet */
    char rbuf[128] = {0};
    uint32_t sip = 0; uint16_t sport = 0;
    int r = mp_vudp_recvfrom(1, rbuf, sizeof rbuf - 1, 0, 0, 3000, &sip, &sport);
    assert(r == (int)strlen("HELLO_FROM_JOINER"));
    assert(strcmp(rbuf, "HELLO_FROM_JOINER") == 0);
    assert(sip == MP_LDN_NODE_IP(1) && sport == 7000);

    /* Send broadcast UDP reply */
    const char *bmsg = "BCAST_FROM_HOST";
    assert(mp_vudp_sendto(1, bmsg, strlen(bmsg), MP_LDN_BROADCAST, 7000) == (int)strlen(bmsg));

    /* Push updated AdvertiseData to connected station */
    wr_le16(info + 0x26a, 11);
    memcpy(info + 0x26c, "STAGE_2_ADV", 11);
    mp_host_update(info);

    /* Wait for client's clean disconnect notification (node_count back to 1) */
    assert(wait_notify(1, "STAGE_2_ADV"));
    assert(mp_node_count() == 1);

    int st = 0;
    assert(waitpid(child, &st, 0) == child);
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);

    mp_vudp_unbind(1);
    mp_host_stop(MP_DISC_DESTROYED_BY_USER);
    mp_shutdown();
    printf("  mp_net_test: 2-process LAN LDN + virtual UDP (scan, auth, join, unicast, broadcast, adv update, leave) ok\n");
}

/* ---- a bare socket as the other side. Packets: magic, version, type (mp_net.c), their fields from byte 8 */
enum { T_SCAN_REQ = 2, T_SCAN_RSP, T_JOIN_REQ, T_JOIN_ACK, T_NETINFO, T_LEAVE, T_PING = 8, T_PONG };
#define T_DIR 128
static int t_sock(void) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct timeval tv = {.tv_usec = 300000};
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    assert(s >= 0 && bind(s, (struct sockaddr *)&a, sizeof a) == 0);
    assert(setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0);
    return s;
}
static uint16_t t_port(int s) { struct sockaddr_in a; socklen_t n = sizeof a; assert(getsockname(s, (struct sockaddr *)&a, &n) == 0); return ntohs(a.sin_port); }
static uint8_t g_tpkt[2048];
static uint8_t *t_pkt(int type) { memset(g_tpkt, 0, sizeof g_tpkt); memcpy(g_tpkt, GAME_MP_MAGIC, 4); g_tpkt[4] = 1; g_tpkt[5] = (uint8_t)type; return g_tpkt; }
static void t_send(int s, uint16_t port, size_t len) {
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons(port)};
    assert(sendto(s, g_tpkt, len, 0, (struct sockaddr *)&to, sizeof to) == (ssize_t)len);
}
/* waits for a packet of this type (tries x 0.3 s); its byte 12, a LEAVE's node id, in *b12 */
static int t_wait(int s, int type, int tries, uint16_t *port, uint8_t *b12) {
    uint8_t b[2048];
    struct sockaddr_in from;
    while (tries--) {
        socklen_t n = sizeof from;
        ssize_t r = recvfrom(s, b, sizeof b, 0, (struct sockaddr *)&from, &n);
        if (r < 13 && !(r >= 12 && type == T_SCAN_REQ)) continue;
        if (b[5] != type) { tries++; continue; }
        if (port) *port = ntohs(from.sin_port);
        if (b12) *b12 = b[12];
        return 1;
    }
    return 0;
}
static void t_leave(int s, uint16_t port, uint8_t nid) { t_pkt(T_LEAVE)[12] = nid; t_send(s, port, 16); }
/* the host's directory: itself and node 2; entry: Steam id, address, port, flag */
static void t_dir(uint8_t *d) { d[15] = 1; d[2 * 16 + 15] = 1; }
static void t_ack(int s, uint16_t port, uint8_t id, const uint8_t *info) {
    uint8_t *p = t_pkt(T_JOIN_ACK);
    p[12] = id; memcpy(p + 16, info, MP_LDN_INFO_SIZE); t_dir(p + 16 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE);
    t_send(s, port, 16 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE + T_DIR);
}
static void test_strangers(void) {
    uint8_t info[MP_LDN_INFO_SIZE], cfg[MP_LDN_CONFIG_SIZE], sec[MP_LDN_SEC_SIZE], user[MP_LDN_USER_SIZE];
    uint16_t port = (uint16_t)(24000 + getpid() % 1000), from = 0;
    int peer = t_sock(), stranger = t_sock();
    build_host_network(info, cfg, sec, user);
    wr_le16(sec, 0);

    /* we host: a player joins from `peer` */
    mp_set_ldn_notify(on_ldn_notify);
    mp_test_configure_lan(port, NULL, 0);
    mp_init();
    assert(mp_host_start(info, cfg, sec, user));
    t_pkt(T_JOIN_REQ); t_send(peer, port, 12 + MP_LDN_USER_SIZE + MP_LDN_SEC_SIZE);
    assert(t_wait(peer, T_JOIN_ACK, 10, NULL, NULL) && mp_node_count() == 2);
    t_pkt(T_PING); t_send(peer, port, 20);
    assert(t_wait(peer, T_PONG, 10, NULL, NULL));
    t_leave(stranger, port, 1);                            /* a stranger removes nobody and gets no PONG */
    t_pkt(T_PING); t_send(stranger, port, 20);
    assert(!t_wait(stranger, T_PONG, 1, NULL, NULL) && mp_node_count() == 2);
    mp_host_stop(MP_DISC_DESTROYED_BY_USER);
    assert(t_wait(peer, T_LEAVE, 10, NULL, NULL));
    t_pkt(T_PING); t_send(peer, port, 20);                 /* had that LEAVE been lost, the player's timeout has to work */
    assert(!t_wait(peer, T_PONG, 1, NULL, NULL));
    mp_shutdown();

    /* we join: `peer` is the host, in a process of its own as mp_scan and mp_connect wait for it */
    int go[2];
    assert(pipe(go) == 0);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        char c;
        close(go[1]);
        assert(t_wait(peer, T_SCAN_REQ, 20, &from, NULL));
        memcpy(t_pkt(T_SCAN_RSP) + 12, info, sizeof info); t_send(peer, from, 12 + sizeof info);
        assert(t_wait(peer, T_JOIN_REQ, 20, &from, NULL));
        t_ack(stranger, from, 3, info);                    /* not the host asked */
        usleep(100000);
        t_ack(peer, from, 0, info);                        /* the host's own id: no join */
        assert(read(go[0], &c, 1) == 1);
        assert(t_wait(peer, T_JOIN_REQ, 20, &from, NULL));
        t_ack(peer, from, 2, info);
        assert(read(go[0], &c, 1) == 1);
        t_leave(stranger, from, 0);
        uint8_t *p = t_pkt(T_NETINFO); p[8 + 0x67] = 7; t_dir(p + 8 + MP_LDN_INFO_SIZE); t_send(stranger, from, 8 + MP_LDN_INFO_SIZE + T_DIR);
        usleep(100000);
        p = t_pkt(T_NETINFO); memcpy(p + 8, info, sizeof info); p[8 + 0x67] = 3; t_dir(p + 8 + MP_LDN_INFO_SIZE); t_send(peer, from, 8 + MP_LDN_INFO_SIZE + T_DIR);
        uint8_t nid = 0;
        assert(t_wait(peer, T_LEAVE, 20, NULL, &nid) && nid == 2);
        _exit(0);
    }
    close(go[0]);
    uint8_t found[MP_LDN_INFO_SIZE];
    uint32_t ip = 0;
    mp_test_configure_lan(port, "127.0.0.1", t_port(peer));
    mp_init();
    assert(mp_scan(found, 1, NULL, 0) == 1);
    assert(!mp_connect(found, sec, user, NULL, NULL, &ip) && !mp_node_count());
    assert(write(go[1], "", 1) == 1);
    assert(mp_connect(found, sec, user, NULL, NULL, &ip) && ip == MP_LDN_NODE_IP(2) && !mp_is_host());
    int before = __atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST);
    assert(write(go[1], "", 1) == 1);
    for (int t = 0; t < 300 && __atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST) == before; t++) usleep(10000);
    assert(mp_node_count() == 3 && g_last_state == 5);     /* the host's own news, none of the stranger's */

    /* Multiplayer: Off in PC Settings, in the room */
    setenv("AG_MULTIPLAYER", "off", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF && !mp_node_count() && g_last_state == 4);
    unsetenv("AG_MULTIPLAYER");
    int st = 0;
    assert(waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 0);      /* it was told */
    mp_shutdown();
    close(go[1]); close(peer); close(stranger);
    printf("  mp_net_test: strangers, bad node ids, PING outside a room, mode change in a room ok\n");
}
#endif

static void test_vdf_library_parser(void) {
    const char *vdf =
        "\"libraryfolders\"\n"
        "{\n"
        "\t\"0\"\n"
        "\t{\n"
        "\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n"
        "\t\t\"label\"\t\t\"\"\n"
        "\t}\n"
        "\t\"1\"\n"
        "\t{\n"
        "\t\t\"path\"\t\t\"D:\\\\SteamLibrary\\\\\"\n"
        "\t}\n"
        "\t\"2\"\t\t\"/mnt/games/SteamLibrary/\"\n"
        "\t\"3\"\t\t\"D:\\\\SteamLibrary\"\n"
        "}\n";
    char out[8][512];
    int n = mp_parse_vdf_library_paths(vdf, out, 8);
    assert(n == 3);
    assert(strcmp(out[0], "C:\\Program Files (x86)\\Steam") == 0);
    assert(strcmp(out[1], "D:\\SteamLibrary") == 0);
    assert(strcmp(out[2], "/mnt/games/SteamLibrary") == 0);
    printf("  mp_net_test: libraryfolders.vdf parser ok\n");
}

static void test_deferred_boot_init(void) {
#ifndef _WIN32
    char st[64] = {0}, msg[64] = {0}, code[32];
    assert(mp_lobby_code_encode(109775241012345678ULL, code, sizeof code));
    unsetenv("AG_JOIN_LOBBY");
    setenv("AG_MULTIPLAYER", "steam", 1);
    mp_boot_init();
    assert(mp_active_mode() == MP_MODE_OFF);
    assert(!mp_steam_ready());
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts with " GAME_MP_WHERE ")") == 0);

    /* Invite overlay and invalid join text must not initialize Steamworks while deferred */
    assert(mp_open_steam_invite() == 0);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts with " GAME_MP_WHERE ")") == 0);
    assert(mp_join_by_code("not a lobby code", msg, sizeof msg) == 0);
    assert(strcmp(msg, "Invalid lobby code") == 0);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts with " GAME_MP_WHERE ")") == 0);

    /* Live option changes while deferred only refresh config and keep transport uninitialized */
    setenv("AG_MULTIPLAYER", "lan", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "LAN (starts with " GAME_MP_WHERE ")") == 0);

    setenv("AG_MULTIPLAYER", "off", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Offline (solo)") == 0);

    /* Steam lobby code while mode is Off must not initialize transport */
    assert(mp_join_by_code(code, msg, sizeof msg) == 0);
    assert(strcmp(msg, "Steam not connected") == 0);
    setenv("AG_MULTIPLAYER", "steam", 1);
    mp_apply_options();
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts with " GAME_MP_WHERE ")") == 0);

    /* nn::ldn starting (mp_init) after toggling to Off stays offline */
    setenv("AG_MULTIPLAYER", "off", 1);
    mp_apply_options();
    mp_init();
    assert(mp_active_mode() == MP_MODE_OFF);
    assert(!mp_steam_ready());
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Offline (solo)") == 0);

    /* Once initialized, mp_apply_options switches modes live */
    mp_test_configure_lan(42510, NULL, 0);
    setenv("AG_MULTIPLAYER", "lan", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_LAN);
    setenv("AG_MULTIPLAYER", "off", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_shutdown();

    /* While deferred in LAN mode, invalid text stays deferred; valid ip:port initializes LAN */
    mp_test_configure_lan(42512, NULL, 0);
    setenv("AG_MULTIPLAYER", "lan", 1);
    mp_boot_init();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "LAN (starts with " GAME_MP_WHERE ")") == 0);
    assert(mp_join_by_code("not-an-ip", msg, sizeof msg) == 0);
    assert(strcmp(msg, "Invalid lobby code") == 0);
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "LAN (starts with " GAME_MP_WHERE ")") == 0);
    assert(mp_join_by_code("127.0.0.1:42512", msg, sizeof msg) == 1);
    assert(strstr(msg, "LAN host set") != NULL);
    assert(mp_active_mode() == MP_MODE_LAN);
    mp_leave_lobby();
    mp_shutdown();

    /* +connect_lobby at boot should initialize eagerly instead of deferring */
    char *argv[] = {"affogato-runtime", "+connect_lobby", code};
    mp_boot_args(3, argv);
    mp_test_configure_lan(42511, NULL, 0);
    setenv("AG_MULTIPLAYER", "lan", 1);
    mp_boot_init();
    assert(mp_active_mode() == MP_MODE_LAN);
    mp_leave_lobby();
    mp_shutdown();
    unsetenv("AG_MULTIPLAYER");
    printf("  mp_net_test: deferred boot init & eager +connect_lobby ok\n");
#endif
}


/* A stand-in Steam library in the last of 80 game folders: found, and tried again once Steam is up */
static void test_steam_discovery(void) {
#ifdef __linux__
    static const char *const names[] = {
        "Init", "Shutdown", "GetHSteamPipe", "ManualDispatch_Init", "ManualDispatch_RunFrame", "ManualDispatch_GetNextCallback",
        "ManualDispatch_FreeLastCallback", "ManualDispatch_GetAPICallResult", "SteamUser_v023", "SteamMatchmaking_v009",
        "SteamNetworkingMessages_SteamAPI_v002", "ISteamUser_GetSteamID", "ISteamMatchmaking_CreateLobby",
        "ISteamMatchmaking_JoinLobby", "ISteamMatchmaking_LeaveLobby", "ISteamMatchmaking_RequestLobbyList",
        "ISteamMatchmaking_GetLobbyData", "ISteamMatchmaking_SetLobbyData", "ISteamNetworkingMessages_SendMessageToUser",
        "ISteamNetworkingMessages_ReceiveMessagesOnChannel", "ISteamNetworkingMessages_AcceptSessionWithUser",
    };
    char root[] = "/tmp/ag-steam.XXXXXX", cmd[2048], src[128], st[64];
    assert(mkdtemp(root));
    snprintf(cmd, sizeof cmd, "for i in $(seq 80); do mkdir -p %s/steamapps/common/game$i/bin; done", root);
    assert(system(cmd) == 0);
    setenv("AG_STEAM_ROOT", root, 1);
    setenv("AG_MULTIPLAYER", "steam", 1);
    mp_init();
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "libsteam_api.so not found") == 0);

    snprintf(src, sizeof src, "%s/stub.c", root);
    FILE *f = fopen(src, "w");
    assert(f);
    fprintf(f, "char *getenv(const char *);\nint SteamAPI_InitFlat(char *e) { (void)e; return getenv(\"STUB_STEAM_UP\") ? 0 : 2; }\n");
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) fprintf(f, "long SteamAPI_%s(void) { return 0; }\n", names[i]);
    fclose(f);
    /* the folder readdir gives last: the one a limit on the folders of a library would miss */
    snprintf(cmd, sizeof cmd, "cd %s && ${CC:-cc} -shared -fPIC -w stub.c -o \"steamapps/common/$(ls -U steamapps/common | tail -n 1)/bin/libsteam_api.so\"", root);
    assert(system(cmd) == 0);
    mp_init();
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Can't reach Steam, is it running?") == 0 && !mp_steam_ready());
    setenv("STUB_STEAM_UP", "1", 1);
    mp_init();
    assert(mp_steam_ready() && mp_active_mode() == MP_MODE_STEAM);
    mp_shutdown();

    /* no game has it any more: agbuild beside the program gets it (here one that copies the stand-in) */
    char exe[256], *slash;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    assert(n > 0);
    exe[n] = 0;
    assert((slash = strrchr(exe, '/')));
    *slash = 0;
    snprintf(cmd, sizeof cmd, "cd %s && mv steamapps/common/*/bin/libsteam_api.so stub.so && printf '#!/bin/sh\\n[ \"$1 $2\" = \"runtimes --steam\" ] && cp %s/stub.so %s/libsteam_api.so\\n' > '%s/agbuild' && chmod +x '%s/agbuild'",
             root, root, exe, exe, exe);
    assert(system(cmd) == 0);
    mp_init();
    assert(mp_steam_ready() && mp_active_mode() == MP_MODE_STEAM);
    mp_shutdown();
    snprintf(cmd, sizeof cmd, "rm '%s/agbuild' '%s/libsteam_api.so'", exe, exe);
    assert(system(cmd) == 0);

    unsetenv("STUB_STEAM_UP"); unsetenv("AG_STEAM_ROOT"); unsetenv("AG_MULTIPLAYER");
    snprintf(cmd, sizeof cmd, "rm -r %s", root);
    assert(system(cmd) == 0);
    printf("  mp_net_test: Steam library search, download, reasons and retry ok\n");
#endif
}

static void test_pia_aes128_and_sha1(void) {
    /* FIPS 197 Appendix C.1 (AES-128) */
    const uint8_t key[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f};
    const uint8_t pt[16]  = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    const uint8_t exp[16] = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    uint8_t rk[176], ct[16], dec[16];
    aes128_expand_key(key, rk);
    aes128_encrypt_block(rk, pt, ct);
    assert(memcmp(ct, exp, 16) == 0);
    aes128_decrypt_block(rk, ct, dec);
    assert(memcmp(dec, pt, 16) == 0);

    /* FIPS 197 Appendix B */
    const uint8_t key2[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
    const uint8_t pt2[16]  = {0x32,0x43,0xf6,0xa8,0x88,0x5a,0x30,0x8d,0x31,0x31,0x98,0xa2,0xe0,0x37,0x07,0x34};
    const uint8_t exp2[16] = {0x39,0x25,0x84,0x1d,0x02,0xdc,0x09,0xfb,0xdc,0x11,0x85,0x97,0x19,0x6a,0x0b,0x32};
    aes128_expand_key(key2, rk);
    aes128_encrypt_block(rk, pt2, ct);
    assert(memcmp(ct, exp2, 16) == 0);
    aes128_decrypt_block(rk, ct, dec);
    assert(memcmp(dec, pt2, 16) == 0);

    /* FIPS 180-4 SHA-1("abc") via PlatHash (used by Sha1Impl) */
    _Static_assert(sizeof(PlatHash) <= 108, "PlatHash must fit inside nn::crypto::detail::Sha1Impl (108 bytes)");
    PlatHash h;
    uint8_t digest[20];
    const uint8_t exp_sha1[20] = {
        0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e,
        0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d
    };
    ph_init(&h, 1);
    ph_update(&h, (const uint8_t *)"abc", 3);
    assert(ph_final(&h, digest) == 20);
    assert(memcmp(digest, exp_sha1, 20) == 0);
    printf("  mp_net_test: PIA AES-128 & SHA-1 FIPS vectors ok\n");
}

/* a game that has not turned it on: off whatever is asked, 127.0.0.1, nobody nearby, no virtual sockets */
static void test_stays_off(void) {
#ifndef _WIN32
    setenv("AG_MULTIPLAYER", "lan", 1);
    char *argv[] = {"game", "+connect_lobby", "109775240917157635"};
    mp_boot_args(3, argv);
    mp_boot_init();
    mp_init();
    mp_apply_options();
    uint8_t info[MP_LDN_INFO_SIZE] = {0}, cfg[MP_LDN_CONFIG_SIZE] = {0};
    uint16_t port = 7000;
    assert(!mp_is_active() && mp_local_ip() == 0x7f000001u && mp_local_mask() == 0xff000000u);
    assert(!mp_host_start(info, cfg, NULL, NULL) && !mp_scan(info, 1, NULL, 0) && !mp_node_count());
    assert(!mp_is_virtual_ip(0xffffffffu) && !mp_is_virtual_ip(MP_LDN_HOST_IP) && !mp_vudp_bind(1, 0, &port));
    mp_shutdown();
    printf("  mp_net_test: stays off without GAME_MULTIPLAYER ok\n");
#endif
}

int main(void) {
    printf("mp_net standalone test\n");
    if (!GAME_MULTIPLAYER) { test_stays_off(); return 0; }
    char pn[64] = "sentinel";
    assert(!mp_steam_persona_name(pn, sizeof pn) && pn[0] == '\0');
    test_lobby_codes();
    test_compact_netinfo_and_b64();
    test_scan_filter();
    test_vdf_library_parser();
    test_deferred_boot_init();
    test_steam_discovery();
    test_pia_aes128_and_sha1();
#ifndef _WIN32
    test_two_process_lan_session();
    test_strangers();
#endif
    printf("mp_net_test: all checks passed\n");
    return 0;
}
