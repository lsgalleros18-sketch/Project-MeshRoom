/* SHA-256 from FIPS 180-4, only because no hash is available to both the
 * firmware (PSA) and the host suite (no mbedtls). One implementation, both
 * builds, vectors in tests/host/test_auth.c. */
#include "mesh_auth.h"

#include <stdio.h>
#include <string.h>

static const uint32_t s_k[64] = {
    0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5,
    0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
    0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3,
    0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
    0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC,
    0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
    0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7,
    0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
    0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13,
    0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
    0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3,
    0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
    0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5,
    0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
    0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208,
    0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2,
};

static const uint32_t s_h0[8] = {
    0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
    0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19,
};

static size_t bounded_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) ++n;
    return n;
}

static uint32_t ror(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(uint32_t h[8], const uint8_t block[64])
{
    uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i)
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    for (unsigned i = 16; i < 64; ++i) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], q = h[7];
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t t1 = q + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + s_k[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        q = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += q;
}

void mesh_auth_sha256(const uint8_t *data, size_t length, uint8_t out[32])
{
    uint32_t h[8];
    memcpy(h, s_h0, sizeof h);
    size_t i = 0;
    for (; i + 64 <= length; i += 64) sha256_block(h, data + i);
    uint8_t tail[128];
    memset(tail, 0, sizeof tail);
    size_t rem = length - i;
    if (rem) memcpy(tail, data + i, rem);
    tail[rem] = 0x80;
    size_t total = rem < 56 ? 64 : 128;
    uint64_t bits = (uint64_t)length * 8u;
    for (unsigned j = 0; j < 8; ++j) tail[total - 1 - j] = (uint8_t)(bits >> (8 * j));
    sha256_block(h, tail);
    if (total == 128) sha256_block(h, tail + 64);
    for (unsigned j = 0; j < 8; ++j) {
        out[j * 4] = (uint8_t)(h[j] >> 24); out[j * 4 + 1] = (uint8_t)(h[j] >> 16);
        out[j * 4 + 2] = (uint8_t)(h[j] >> 8); out[j * 4 + 3] = (uint8_t)h[j];
    }
}

/* Callers only ever hash a salt plus a bounded field, so the message is 64
 * bytes plus at most 2 * PASSWORD_MAX. */
static bool hmac_sha256(const uint8_t *key, size_t key_length, const uint8_t *msg, size_t msg_length, uint8_t out[32])
{
    uint8_t pad[64], buffer[64 + 2 * MESH_AUTH_PASSWORD_MAX];
    memset(pad, 0, sizeof pad);
    if (key_length > sizeof pad) mesh_auth_sha256(key, key_length, pad);
    else memcpy(pad, key, key_length);
    if (msg_length > sizeof buffer - 64) return false;
    for (unsigned i = 0; i < 64; ++i) buffer[i] = (uint8_t)(pad[i] ^ 0x36);
    memcpy(buffer + 64, msg, msg_length);
    uint8_t inner[32];
    mesh_auth_sha256(buffer, 64 + msg_length, inner);
    for (unsigned i = 0; i < 64; ++i) buffer[i] = (uint8_t)(pad[i] ^ 0x5c);
    memcpy(buffer + 64, inner, sizeof inner);
    mesh_auth_sha256(buffer, 64 + sizeof inner, out);
    return true;
}

void mesh_auth_kdf(const uint8_t salt[MESH_AUTH_SALT], const char *password, uint8_t out[MESH_AUTH_VERIFIER])
{
    uint8_t buffer[MESH_AUTH_SALT + MESH_AUTH_PASSWORD_MAX];
    size_t length = password ? bounded_len(password, MESH_AUTH_PASSWORD_MAX) : 0;
    memcpy(buffer, salt, MESH_AUTH_SALT);
    if (length) memcpy(buffer + MESH_AUTH_SALT, password, length);
    mesh_auth_sha256(buffer, MESH_AUTH_SALT + length, out);
    for (unsigned i = 1; i < MESH_AUTH_ITERATIONS; ++i) {
        memcpy(buffer, out, MESH_AUTH_VERIFIER);
        memcpy(buffer + MESH_AUTH_VERIFIER, salt, MESH_AUTH_SALT);
        mesh_auth_sha256(buffer, MESH_AUTH_VERIFIER + MESH_AUTH_SALT, out);
    }
}

void mesh_auth_proof(const uint8_t verifier[MESH_AUTH_VERIFIER],
                     const uint8_t challenge[MESH_AUTH_CHALLENGE], uint8_t out[32])
{
    (void)hmac_sha256(verifier, MESH_AUTH_VERIFIER, challenge, MESH_AUTH_CHALLENGE, out);
}

void mesh_auth_init(mesh_auth_t *auth, unsigned session_cap)
{
    if (!auth) return;
    memset(auth, 0, sizeof *auth);
    if (session_cap < 4) session_cap = 4;
    auth->cap = session_cap > MESH_AUTH_MAX_SESSIONS ? MESH_AUTH_MAX_SESSIONS : session_cap;
}

unsigned mesh_auth_set_cap(mesh_auth_t *auth, unsigned session_cap)
{
    if (!auth) return 0;
    if (session_cap < 4) session_cap = 4;
    if (session_cap > MESH_AUTH_MAX_SESSIONS) session_cap = MESH_AUTH_MAX_SESSIONS;
    for (unsigned i = session_cap; i < MESH_AUTH_MAX_SESSIONS; ++i)
        memset(&auth->sessions[i], 0, sizeof auth->sessions[i]);
    auth->cap = session_cap;
    return auth->cap;
}

bool mesh_auth_name_valid(const char *name)
{
    size_t n = name ? bounded_len(name, MESH_AUTH_NAME) : 0;
    if (!n || n >= MESH_AUTH_NAME) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

mesh_auth_user_t *mesh_auth_find(mesh_auth_t *auth, const char *name)
{
    if (!auth || !name) return NULL;
    for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i)
        if (auth->users[i].used && strcmp(auth->users[i].name, name) == 0) return &auth->users[i];
    return NULL;
}

bool mesh_auth_add_builtin_admin(mesh_auth_t *auth, const uint8_t salt[MESH_AUTH_SALT],
                                 const uint8_t verifier[MESH_AUTH_VERIFIER])
{
    if (!auth || !salt || !verifier) return false;
    mesh_auth_user_t *user = mesh_auth_find(auth, "admin");
    if (!user) {
        for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i)
            if (!auth->users[i].used) { user = &auth->users[i]; break; }
    }
    if (!user) return false;
    memset(user, 0, sizeof *user);
    user->used = true;
    user->admin = true;
    user->enabled = true;
    user->builtin = true;
    snprintf(user->name, sizeof user->name, "admin");
    memcpy(user->salt, salt, MESH_AUTH_SALT);
    memcpy(user->verifier, verifier, MESH_AUTH_VERIFIER);
    return true;
}

bool mesh_auth_add_user(mesh_auth_t *auth, const char *name, bool admin,
                        const uint8_t salt[MESH_AUTH_SALT], const uint8_t verifier[MESH_AUTH_VERIFIER])
{
    if (!auth || !salt || !verifier || !mesh_auth_name_valid(name)) return false;
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (user && user->builtin) return false;
    if (!user) {
        for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i)
            if (!auth->users[i].used) { user = &auth->users[i]; break; }
    }
    if (!user) return false;
    memset(user, 0, sizeof *user);
    user->used = true;
    user->admin = admin;
    user->enabled = true;
    snprintf(user->name, sizeof user->name, "%s", name);
    memcpy(user->salt, salt, MESH_AUTH_SALT);
    memcpy(user->verifier, verifier, MESH_AUTH_VERIFIER);
    return true;
}

/* A removed or rotated account must not keep a live session. */
static void fail_clear(mesh_auth_t *auth, const char *name);
static void drop_sessions(mesh_auth_t *auth, const char *name)
{
    for (unsigned i = 0; i < MESH_AUTH_MAX_SESSIONS; ++i)
        if (auth->sessions[i].used && strcmp(auth->sessions[i].user, name) == 0)
            memset(&auth->sessions[i], 0, sizeof auth->sessions[i]);
}

static mesh_auth_fail_t *fail_lookup(mesh_auth_t *auth, const char *name, uint32_t station)
{
    for (unsigned i = 0; i < MESH_AUTH_FAIL_SLOTS; ++i)
        if (auth->failures[i].used && auth->failures[i].station == station &&
            strcmp(auth->failures[i].name, name) == 0) return &auth->failures[i];
    return NULL;
}

static mesh_auth_fail_t *fail_get(mesh_auth_t *auth, const char *name, uint32_t station, uint32_t now_ms)
{
    mesh_auth_fail_t *slot = NULL, *oldest = NULL, *any = NULL;
    for (unsigned i = 0; i < MESH_AUTH_FAIL_SLOTS; ++i) {
        mesh_auth_fail_t *e = &auth->failures[i];
        if (e->used && e->station == station && strcmp(e->name, name) == 0) return e;
        if (!e->used && !slot) slot = e;
        if (!e->used) continue;
        if (!any || (int32_t)(e->last_ms - any->last_ms) < 0) any = e;
        /* Never drop an active lock just to make room for another name. */
        if (e->lock_until && (int32_t)(now_ms - e->lock_until) < 0) continue;
        if (!oldest || (int32_t)(e->last_ms - oldest->last_ms) < 0) oldest = e;
    }
    if (!slot) slot = oldest ? oldest : any;
    memset(slot, 0, sizeof *slot);
    slot->used = true;
    slot->station = station;
    slot->last_ms = now_ms;
    snprintf(slot->name, sizeof slot->name, "%s", name);
    return slot;
}

static void fail_clear(mesh_auth_t *auth, const char *name)
{
    for (unsigned i = 0; i < MESH_AUTH_FAIL_SLOTS; ++i)
        if (auth->failures[i].used && strcmp(auth->failures[i].name, name) == 0)
            memset(&auth->failures[i], 0, sizeof auth->failures[i]);
}

static mesh_auth_result_t fail_record(mesh_auth_fail_t *fail, uint32_t now_ms)
{
    fail->last_ms = now_ms;
    if (++fail->fails >= MESH_AUTH_FAIL_MAX) {
        fail->fails = 0;
        fail->lock_until = now_ms + MESH_AUTH_LOCK_MS;
        return MESH_AUTH_LOCKED;
    }
    return MESH_AUTH_BAD;
}

bool mesh_auth_login_locked(mesh_auth_t *auth, const char *name, uint32_t station,
                            uint32_t now_ms, uint32_t *retry_ms)
{
    if (!auth || !name) return false;
    mesh_auth_fail_t *fail = fail_lookup(auth, name, station);
    if (!fail || !fail->lock_until || (int32_t)(now_ms - fail->lock_until) >= 0) return false;
    if (retry_ms) *retry_ms = fail->lock_until - now_ms;
    return true;
}

bool mesh_auth_remove_user(mesh_auth_t *auth, const char *name)
{
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (!user || user->builtin) return false;
    if (user->admin) {
        unsigned admins = 0;
        for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i)
            if (auth->users[i].used && auth->users[i].admin && auth->users[i].enabled) ++admins;
        if (admins < 2) return false;
    }
    memset(user, 0, sizeof *user);
    drop_sessions(auth, name);
    fail_clear(auth, name);
    return true;
}

static unsigned enabled_admins(const mesh_auth_t *auth, const mesh_auth_user_t *skip)
{
    unsigned n = 0;
    for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i)
        if (auth->users[i].used && auth->users[i].admin && auth->users[i].enabled &&
            &auth->users[i] != skip) ++n;
    return n;
}

bool mesh_auth_set_enabled(mesh_auth_t *auth, const char *name, bool enabled)
{
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (!user) return false;
    if (user->builtin) return false;
    if (!enabled && user->admin && enabled_admins(auth, user) == 0) return false;
    user->enabled = enabled;
    if (!enabled) drop_sessions(auth, name);
    return true;
}

bool mesh_auth_set_admin(mesh_auth_t *auth, const char *name, bool admin)
{
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (!user) return false;
    if (user->builtin) return false;
    if (!admin && user->enabled && enabled_admins(auth, user) == 0) return false;
    user->admin = admin;
    /* A session carries the role it was opened with. */
    drop_sessions(auth, name);
    return true;
}

bool mesh_auth_set_display(mesh_auth_t *auth, const char *name, const char *display)
{
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (!user || user->builtin) return false;
    snprintf(user->display, sizeof user->display, "%s", display ? display : "");
    return true;
}

bool mesh_auth_set_verifier(mesh_auth_t *auth, const char *name,
                            const uint8_t salt[MESH_AUTH_SALT], const uint8_t verifier[MESH_AUTH_VERIFIER])
{
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (!user || !salt || !verifier) return false;
    memcpy(user->salt, salt, MESH_AUTH_SALT);
    memcpy(user->verifier, verifier, MESH_AUTH_VERIFIER);
    fail_clear(auth, name);
    drop_sessions(auth, name);
    return true;
}

const mesh_auth_user_t *mesh_auth_user(const mesh_auth_t *auth, const char *name)
{
    return mesh_auth_find((mesh_auth_t *)auth, name);
}

const mesh_auth_user_t *mesh_auth_user_at(const mesh_auth_t *auth, unsigned index)
{
    return auth && index < MESH_AUTH_MAX_USERS ? &auth->users[index] : NULL;
}

bool mesh_auth_provisioned(const mesh_auth_t *auth)
{
    if (!auth) return false;
    for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i)
        if (auth->users[i].used && auth->users[i].admin && auth->users[i].enabled) return true;
    return false;
}

void mesh_auth_new_challenge(mesh_auth_t *auth, const char *name,
                             const uint8_t random[MESH_AUTH_CHALLENGE], uint32_t now_ms)
{
    mesh_auth_user_t *user = mesh_auth_name_valid(name) ? mesh_auth_find(auth, name) : NULL;
    if (!random || !user) return;
    memcpy(user->challenge, random, MESH_AUTH_CHALLENGE);
    user->challenge_ms = now_ms;
    user->challenge_live = true;
}

unsigned mesh_auth_sessions_in_use(const mesh_auth_t *auth)
{
    unsigned n = 0;
    if (!auth) return 0;
    for (unsigned i = 0; i < MESH_AUTH_MAX_SESSIONS; ++i) if (auth->sessions[i].used) ++n;
    return n;
}

void mesh_auth_purge(mesh_auth_t *auth, uint32_t now_ms)
{
    if (!auth) return;
    for (unsigned i = 0; i < MESH_AUTH_MAX_SESSIONS; ++i) {
        mesh_auth_session_t *s = &auth->sessions[i];
        if (s->used && (uint32_t)(now_ms - s->last_ms) >= MESH_AUTH_IDLE_MS) memset(s, 0, sizeof *s);
    }
    for (unsigned i = 0; i < MESH_AUTH_WAIT_MAX; ++i)
        if (auth->waiting[i].used && (uint32_t)(now_ms - auth->waiting[i].since_ms) >= MESH_AUTH_WAIT_MS)
            memset(&auth->waiting[i], 0, sizeof auth->waiting[i]);
    for (unsigned i = 0; i < MESH_AUTH_MAX_USERS; ++i) {
        mesh_auth_user_t *u = &auth->users[i];
        if (u->challenge_live && (uint32_t)(now_ms - u->challenge_ms) >= MESH_AUTH_CHALLENGE_MS)
            u->challenge_live = false;
    }
}

static void wait_drop(mesh_auth_t *auth, const char *name)
{
    for (unsigned i = 0; i < MESH_AUTH_WAIT_MAX; ++i)
        if (auth->waiting[i].used && strcmp(auth->waiting[i].user, name) == 0)
            memset(&auth->waiting[i], 0, sizeof auth->waiting[i]);
}

static void hex_token(const uint8_t token[16], char out[MESH_AUTH_TOKEN_CHARS + 1])
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 16; ++i) {
        out[i * 2] = digits[token[i] >> 4];
        out[i * 2 + 1] = digits[token[i] & 0x0F];
    }
    out[MESH_AUTH_TOKEN_CHARS] = 0;
}

mesh_auth_result_t mesh_auth_login_station(mesh_auth_t *auth, const char *name, const uint8_t proof[32],
                                           const uint8_t token[16], uint32_t station, uint32_t now_ms,
                                           unsigned *queue_position)
{
    if (queue_position) *queue_position = 0;
    if (!auth || !name || !proof || !token) return MESH_AUTH_BAD;
    mesh_auth_purge(auth, now_ms);
    mesh_auth_fail_t *fail = fail_lookup(auth, name, station);
    if (fail && fail->lock_until && (int32_t)(now_ms - fail->lock_until) < 0) return MESH_AUTH_LOCKED;
    mesh_auth_user_t *user = mesh_auth_find(auth, name);
    if (!user || !user->enabled)
        return fail_record(fail_get(auth, name, station, now_ms), now_ms);
    if (!user->challenge_live) return MESH_AUTH_NO_CHALLENGE;
    user->challenge_live = false;
    uint8_t expected[32];
    mesh_auth_proof(user->verifier, user->challenge, expected);
    if (memcmp(expected, proof, sizeof expected) != 0)
        return fail_record(fail_get(auth, name, station, now_ms), now_ms);
    if (fail) { fail->fails = 0; fail->lock_until = 0; fail->last_ms = now_ms; }
    for (unsigned i = 0; i < auth->cap; ++i) {
        mesh_auth_session_t *s = &auth->sessions[i];
        if (s->used) continue;
        memset(s, 0, sizeof *s);
        s->used = true;
        s->admin = user->admin;
        s->last_ms = now_ms;
        snprintf(s->user, sizeof s->user, "%s", user->name);
        hex_token(token, s->token);
        wait_drop(auth, name);
        return MESH_AUTH_OK;
    }
    unsigned slot = MESH_AUTH_WAIT_MAX, position = 0;
    for (unsigned i = 0; i < MESH_AUTH_WAIT_MAX; ++i) {
        if (auth->waiting[i].used && strcmp(auth->waiting[i].user, name) == 0) { slot = i; break; }
        if (!auth->waiting[i].used && slot == MESH_AUTH_WAIT_MAX) slot = i;
    }
    if (slot == MESH_AUTH_WAIT_MAX) return MESH_AUTH_FULL;
    if (!auth->waiting[slot].used) auth->waiting[slot].since_ms = now_ms;
    snprintf(auth->waiting[slot].user, sizeof auth->waiting[slot].user, "%s", name);
    auth->waiting[slot].used = true;
    for (unsigned i = 0; i < MESH_AUTH_WAIT_MAX; ++i) {
        if (!auth->waiting[i].used) continue;
        if ((int32_t)(auth->waiting[i].since_ms - auth->waiting[slot].since_ms) <= 0) ++position;
    }
    if (queue_position) *queue_position = position;
    return MESH_AUTH_QUEUED;
}

mesh_auth_result_t mesh_auth_login(mesh_auth_t *auth, const char *name, const uint8_t proof[32],
                                   const uint8_t token[16], uint32_t now_ms, unsigned *queue_position)
{
    return mesh_auth_login_station(auth, name, proof, token, 0, now_ms, queue_position);
}

static bool session_lookup(mesh_auth_t *auth, const char *token, uint32_t now_ms, bool touch,
                           bool *admin, char user[MESH_AUTH_NAME])
{
    if (!auth || !token || !*token) return false;
    mesh_auth_purge(auth, now_ms);
    for (unsigned i = 0; i < MESH_AUTH_MAX_SESSIONS; ++i) {
        mesh_auth_session_t *s = &auth->sessions[i];
        if (!s->used || strcmp(s->token, token) != 0) continue;
        if (touch) s->last_ms = now_ms;
        if (admin) *admin = s->admin;
        if (user) snprintf(user, MESH_AUTH_NAME, "%s", s->user);
        return true;
    }
    return false;
}

bool mesh_auth_session(mesh_auth_t *auth, const char *token, uint32_t now_ms,
                       bool *admin, char user[MESH_AUTH_NAME])
{
    return session_lookup(auth, token, now_ms, true, admin, user);
}

bool mesh_auth_peek(mesh_auth_t *auth, const char *token, uint32_t now_ms,
                    bool *admin, char user[MESH_AUTH_NAME])
{
    return session_lookup(auth, token, now_ms, false, admin, user);
}

void mesh_auth_logout(mesh_auth_t *auth, const char *token)
{
    if (!auth || !token) return;
    for (unsigned i = 0; i < MESH_AUTH_MAX_SESSIONS; ++i)
        if (auth->sessions[i].used && strcmp(auth->sessions[i].token, token) == 0)
            memset(&auth->sessions[i], 0, sizeof auth->sessions[i]);
}
