#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mesh_auth.h"

/* Seeds stand in for the per-node salt; the test derives verifiers exactly the
 * way the browser does, so the stored verifier is never handed to login. */
static const char *s_pw[] = {"pw0", "hunter2", "swordfish", "pw3", "pw4", "pw5", "pw6", "pw7"};

static void hex(const char *src, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        unsigned v = 0;
        for (unsigned j = 0; j < 2; ++j) {
            char c = src[i * 2 + j];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else assert(0);
        }
        out[i] = (uint8_t)v;
    }
}

static void expect_hex(const uint8_t *got, size_t n, const char *want)
{
    uint8_t expect[64];
    assert(n <= sizeof expect);
    hex(want, expect, n);
    assert(memcmp(got, expect, n) == 0);
}

static void sha_vectors(void)
{
    uint8_t out[32];
    mesh_auth_sha256((const uint8_t *)"abc", 3, out);
    expect_hex(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    mesh_auth_sha256((const uint8_t *)"", 0, out);
    expect_hex(out, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    /* 56 bytes: the length no longer fits the first padding block. */
    mesh_auth_sha256((const uint8_t *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, out);
    expect_hex(out, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

static void kdf_and_proof_vectors(void)
{
    uint8_t salt[16], verifier[32], challenge[16], proof[32];
    for (unsigned i = 0; i < 16; ++i) salt[i] = (uint8_t)i;
    mesh_auth_kdf(salt, "password", verifier);
    expect_hex(verifier, 32, "09509912d7d54b5c75244b2e94cde385aa4de219afc7d43a3ccd3b3f9a23cc7c");

    for (unsigned i = 0; i < 32; ++i) verifier[i] = (uint8_t)i;
    for (unsigned i = 0; i < 16; ++i) challenge[i] = (uint8_t)(0x20 + i);
    mesh_auth_proof(verifier, challenge, proof);
    expect_hex(proof, 32, "2d718436a7fa1a5153fb28eab9253a186fdac7860cb162005d12c8cbeac1b33c");

    /* Salt and password both matter. */
    uint8_t same_password[32], other_salt[32], other_password[32], salt2[16];
    memcpy(salt2, salt, sizeof salt2);
    salt2[0] ^= 1;
    mesh_auth_kdf(salt, "password", same_password);
    mesh_auth_kdf(salt2, "password", other_salt);
    mesh_auth_kdf(salt, "Password", other_password);
    assert(memcmp(same_password, other_salt, 32) != 0);
    assert(memcmp(same_password, other_password, 32) != 0);
    expect_hex(same_password, 32, "09509912d7d54b5c75244b2e94cde385aa4de219afc7d43a3ccd3b3f9a23cc7c");
}

static void add(mesh_auth_t *auth, const char *name, uint8_t seed, bool admin)
{
    uint8_t salt[16], verifier[32];
    memset(salt, seed, sizeof salt);
    mesh_auth_kdf(salt, s_pw[seed], verifier);
    assert(mesh_auth_add_user(auth, name, admin, salt, verifier));
}

static mesh_auth_result_t login_station(mesh_auth_t *auth, const char *name, uint8_t seed,
                                        uint8_t password_index, uint32_t station, uint32_t now,
                                        uint8_t token_seed, unsigned *pos)
{
    uint8_t salt[16], verifier[32], random[16], proof[32], token[16];
    memset(salt, seed, sizeof salt);
    memset(random, token_seed, sizeof random);
    memset(token, token_seed, sizeof token);
    mesh_auth_kdf(salt, s_pw[password_index], verifier);
    mesh_auth_new_challenge(auth, name, random, now);
    mesh_auth_proof(verifier, random, proof);
    return mesh_auth_login_station(auth, name, proof, token, station, now, pos);
}

static mesh_auth_result_t login(mesh_auth_t *auth, const char *name, uint8_t seed, uint8_t password_index,
                                uint32_t now, uint8_t token_seed, unsigned *pos)
{
    return login_station(auth, name, seed, password_index, 0, now, token_seed, pos);
}

int main(void)
{
    sha_vectors();
    kdf_and_proof_vectors();

    mesh_auth_t auth;
    mesh_auth_init(&auth, 7);
    assert(auth.cap == 7);
    assert(!mesh_auth_provisioned(&auth));
    add(&auth, "admin", 1, true);
    add(&auth, "bob", 2, false);
    assert(mesh_auth_provisioned(&auth));
    assert(mesh_auth_user(&auth, "admin")->admin);
    assert(!mesh_auth_user(&auth, "bob")->admin);

    assert(!mesh_auth_add_user(&auth, "", false, NULL, NULL));
    assert(!mesh_auth_add_user(&auth, "bad name", false, (const uint8_t *)"0123456789abcdef",
                               (const uint8_t *)"0123456789abcdef0123456789abcdef"));
    assert(!mesh_auth_add_user(&auth, "this-name-is-way-too-long-for-the-field", false,
                               (const uint8_t *)"0123456789abcdef",
                               (const uint8_t *)"0123456789abcdef0123456789abcdef"));

    /* Login needs a live challenge for that same user. */
    unsigned pos = 0;
    uint8_t proof[32], token[16];
    memset(token, 9, sizeof token);
    uint8_t salt[16], verifier[32], random[16];
    memset(salt, 1, sizeof salt);
    memset(random, 9, sizeof random);
    mesh_auth_kdf(salt, s_pw[1], verifier);
    mesh_auth_new_challenge(&auth, "admin", random, 1000);
    mesh_auth_proof(verifier, random, proof);
    assert(mesh_auth_login(&auth, "ghost", proof, token, 1000, &pos) == MESH_AUTH_BAD);
    /* Each account keeps its own challenge: asking as bob must not cancel the
     * login admin already started. */
    mesh_auth_new_challenge(&auth, "bob", random, 1000);
    assert(mesh_auth_login(&auth, "admin", proof, token, 1000, &pos) == MESH_AUTH_OK);
    mesh_auth_logout(&auth, "09090909090909090909090909090909");
    /* No challenge for a user who never asked: a live challenge for another
     * account is not accepted. */
    mesh_auth_new_challenge(&auth, "bob", random, 1000);
    assert(mesh_auth_login(&auth, "admin", proof, token, 1000, &pos) == MESH_AUTH_NO_CHALLENGE);

    /* Wrong password five times, then even the right one is locked out. */
    assert(login(&auth, "admin", 1, 0, 2000, 1, &pos) == MESH_AUTH_BAD);
    for (uint32_t i = 0; i < 3; ++i) assert(login(&auth, "admin", 1, 0, 2001 + i, 1, &pos) == MESH_AUTH_BAD);
    assert(login(&auth, "admin", 1, 0, 2005, 1, &pos) == MESH_AUTH_LOCKED);
    assert(login(&auth, "admin", 1, 1, 2006, 2, &pos) == MESH_AUTH_LOCKED);
    uint32_t t = 2006 + MESH_AUTH_LOCK_MS;
    assert(login(&auth, "admin", 1, 1, t, 2, &pos) == MESH_AUTH_OK);
    assert(mesh_auth_sessions_in_use(&auth) == 1);

    /* Failures are counted per station and account: station 1 locking admin
     * does not lock station 2 out, and an unknown name behaves like a wrong
     * password (same errors, same lockout for that station). */
    mesh_auth_t stations;
    mesh_auth_init(&stations, 7);
    add(&stations, "admin", 1, true);
    add(&stations, "bob", 2, true);
    for (uint32_t i = 0; i < 4; ++i)
        assert(login_station(&stations, "admin", 1, 0, 1, 2000 + i, 1, &pos) == MESH_AUTH_BAD);
    assert(login_station(&stations, "admin", 1, 0, 1, 2005, 1, &pos) == MESH_AUTH_LOCKED);
    uint32_t retry = 0;
    assert(mesh_auth_login_locked(&stations, "admin", 1, 2006, &retry));
    assert(retry == MESH_AUTH_LOCK_MS - 1);
    assert(!mesh_auth_login_locked(&stations, "admin", 2, 2006, NULL));
    assert(login_station(&stations, "admin", 1, 1, 1, 2006, 2, &pos) == MESH_AUTH_LOCKED);
    assert(login_station(&stations, "admin", 1, 1, 2, 2006, 2, &pos) == MESH_AUTH_OK);
    assert(login_station(&stations, "ghost", 1, 0, 1, 3000, 3, &pos) == MESH_AUTH_BAD);
    for (uint32_t i = 1; i < 4; ++i)
        assert(login_station(&stations, "ghost", 1, 0, 1, 3000 + i, 3, &pos) == MESH_AUTH_BAD);
    assert(login_station(&stations, "ghost", 1, 0, 1, 3004, 3, &pos) == MESH_AUTH_LOCKED);
    assert(login_station(&stations, "ghost", 1, 0, 2, 3005, 3, &pos) == MESH_AUTH_BAD);
    /* Heavier failure traffic on other names must not evict the active lock. */
    for (uint32_t i = 0; i < MESH_AUTH_FAIL_SLOTS + 2; ++i) {
        char other[16];
        snprintf(other, sizeof other, "other%u", (unsigned)i);
        assert(login_station(&stations, other, 1, 0, 1, 4000 + i, 4, &pos) == MESH_AUTH_BAD);
    }
    assert(login_station(&stations, "admin", 1, 1, 1, 4000, 2, &pos) == MESH_AUTH_LOCKED);
    /* A disabled account fails and locks like a wrong password, not silently. */
    assert(mesh_auth_set_enabled(&stations, "admin", false));
    for (uint32_t i = 0; i < 4; ++i)
        assert(login_station(&stations, "admin", 1, 1, 2, 5000 + i, 2, &pos) == MESH_AUTH_BAD);
    assert(login_station(&stations, "admin", 1, 1, 2, 5004, 2, &pos) == MESH_AUTH_LOCKED);

    /* A proof is good once: the challenge is consumed even when it fails. */
    uint8_t bsalt[16];
    memset(bsalt, 2, sizeof bsalt);
    mesh_auth_kdf(bsalt, s_pw[2], verifier);
    mesh_auth_new_challenge(&auth, "bob", random, t + 1000);
    mesh_auth_proof(verifier, random, proof);
    assert(mesh_auth_login(&auth, "bob", proof, token, t + 1000, &pos) == MESH_AUTH_OK);
    assert(mesh_auth_login(&auth, "bob", proof, token, t + 1000, &pos) == MESH_AUTH_NO_CHALLENGE);

    /* The session knows who it is, and idle timeout ends it. */
    bool admin = false;
    char who[MESH_AUTH_NAME] = {0};
    assert(mesh_auth_session(&auth, "09090909090909090909090909090909", t + 1000, &admin, who));
    assert(!admin && strcmp(who, "bob") == 0);
    /* Logout ends a session early. */
    assert(mesh_auth_session(&auth, "02020202020202020202020202020202", t + 1000, &admin, who));
    assert(admin);
    mesh_auth_logout(&auth, "02020202020202020202020202020202");
    assert(!mesh_auth_session(&auth, "02020202020202020202020202020202", t + 1000, &admin, who));
    /* A real request slides the 30-minute idle timer; a status peek does not. */
    uint32_t touch = t + 1000 + MESH_AUTH_IDLE_MS - 1000;
    assert(mesh_auth_session(&auth, "09090909090909090909090909090909", touch, &admin, who));
    assert(mesh_auth_peek(&auth, "09090909090909090909090909090909", touch + MESH_AUTH_IDLE_MS - 1, &admin, who));
    assert(!mesh_auth_session(&auth, "09090909090909090909090909090909", touch + MESH_AUTH_IDLE_MS, &admin, who));
    /* Signed-out: no cookie or an unknown token never resolves to a user. */
    assert(!mesh_auth_session(&auth, "", touch, &admin, who));
    assert(!mesh_auth_session(&auth, "unknown", touch, &admin, who));

    /* 7 sessions (the configured cap), then the bounded waiting queue. */
    mesh_auth_t full;
    mesh_auth_init(&full, 7);
    add(&full, "admin", 1, true);
    add(&full, "bob", 2, false);
    add(&full, "carol", 3, false);
    add(&full, "dave", 4, false);
    for (uint8_t i = 0; i < 7; ++i) assert(login(&full, "admin", 1, 1, 100, i, &pos) == MESH_AUTH_OK);
    assert(mesh_auth_sessions_in_use(&full) == 7);
    assert(login(&full, "admin", 1, 1, 200, 20, &pos) == MESH_AUTH_QUEUED && pos == 1);
    assert(login(&full, "bob", 2, 2, 201, 21, &pos) == MESH_AUTH_QUEUED && pos == 2);
    assert(login(&full, "carol", 3, 3, 202, 22, &pos) == MESH_AUTH_QUEUED && pos == 3);
    assert(login(&full, "dave", 4, 4, 203, 23, &pos) == MESH_AUTH_FULL);
    /* A freed slot goes to whoever asks next, queued or not. */
    mesh_auth_logout(&full, "00000000000000000000000000000000");
    assert(login(&full, "dave", 4, 4, 204, 24, &pos) == MESH_AUTH_OK);
    assert(login(&full, "carol", 3, 3, 205, 25, &pos) == MESH_AUTH_QUEUED);

    /* Admin user management: the last admin stays, and a changed account loses
     * its sessions instead of keeping a stolen one alive. */
    mesh_auth_t mgmt;
    mesh_auth_init(&mgmt, 7);
    add(&mgmt, "admin", 1, true);
    add(&mgmt, "bob", 2, false);
    assert(login(&mgmt, "bob", 2, 2, 100, 7, &pos) == MESH_AUTH_OK);
    assert(mesh_auth_sessions_in_use(&mgmt) == 1);
    assert(mesh_auth_remove_user(&mgmt, "bob"));
    assert(!mesh_auth_user(&mgmt, "bob"));
    assert(mesh_auth_sessions_in_use(&mgmt) == 0);
    assert(!mesh_auth_remove_user(&mgmt, "bob"));
    assert(!mesh_auth_remove_user(&mgmt, "admin"));
    assert(mesh_auth_provisioned(&mgmt));
    /* A locked account is usable again once its password is rotated. */
    for (unsigned i = 0; i < 4; ++i) assert(login(&mgmt, "admin", 1, 0, 300 + i, 10 + (uint8_t)i, &pos) == MESH_AUTH_BAD);
    assert(login(&mgmt, "admin", 1, 0, 400, 20, &pos) == MESH_AUTH_LOCKED);
    uint8_t nsalt[16], nverifier[32];
    memset(nsalt, 5, sizeof nsalt);
    mesh_auth_kdf(nsalt, s_pw[5], nverifier);
    assert(mesh_auth_set_verifier(&mgmt, "admin", nsalt, nverifier));
    assert(login(&mgmt, "admin", 5, 5, 401, 21, &pos) == MESH_AUTH_OK);
    assert(login(&mgmt, "admin", 1, 1, 402, 22, &pos) == MESH_AUTH_BAD);
    assert(!mesh_auth_set_verifier(&mgmt, "ghost", nsalt, nverifier));

    /* The cap is configurable at runtime, clamped 4-8, and lowering it closes
     * the sessions that sat in slots which no longer exist. */
    mesh_auth_t caps;
    mesh_auth_init(&caps, 8);
    add(&caps, "admin", 1, true);
    for (uint8_t i = 0; i < 8; ++i) assert(login(&caps, "admin", 1, 1, 100, i, &pos) == MESH_AUTH_OK);
    assert(mesh_auth_sessions_in_use(&caps) == 8);
    assert(mesh_auth_set_cap(&caps, 2) == 4);
    assert(mesh_auth_sessions_in_use(&caps) == 4);
    assert(mesh_auth_set_cap(&caps, 99) == 8);
    assert(mesh_auth_sessions_in_use(&caps) == 4);

    /* Disable and roles: a disabled account cannot log in, a role change ends
     * sessions, and the last enabled admin can be neither disabled nor demoted. */
    mesh_auth_t roles;
    mesh_auth_init(&roles, 7);
    add(&roles, "admin", 1, true);
    add(&roles, "bob", 2, false);
    assert(mesh_auth_set_display(&roles, "bob", "Bob the Builder"));
    assert(strcmp(mesh_auth_user(&roles, "bob")->display, "Bob the Builder") == 0);
    assert(!mesh_auth_set_enabled(&roles, "admin", false));
    assert(!mesh_auth_set_admin(&roles, "admin", false));
    assert(mesh_auth_set_enabled(&roles, "bob", false));
    assert(login(&roles, "bob", 2, 2, 500, 3, &pos) == MESH_AUTH_BAD);
    assert(mesh_auth_set_enabled(&roles, "bob", true));
    assert(login(&roles, "bob", 2, 2, 501, 4, &pos) == MESH_AUTH_OK);
    assert(mesh_auth_set_admin(&roles, "bob", true));
    assert(mesh_auth_sessions_in_use(&roles) == 0);
    assert(mesh_auth_set_enabled(&roles, "admin", false));
    assert(mesh_auth_provisioned(&roles));
    assert(!mesh_auth_set_admin(&roles, "bob", false));
    assert(!mesh_auth_set_enabled(&roles, "bob", false));
    assert(mesh_auth_set_display(&roles, "bob", ""));
    assert(mesh_auth_user(&roles, "bob")->display[0] == 0);

    /* Cap is clamped to the supported range. */
    mesh_auth_t clamp;
    mesh_auth_init(&clamp, 2);
    assert(clamp.cap == 4);
    mesh_auth_init(&clamp, 99);
    assert(clamp.cap == MESH_AUTH_MAX_SESSIONS);

    /* Built-in admin: present on every boot, uses one of the eight accounts,
     * cannot be removed, disabled, demoted, or renamed, but can change its
     * password (the firmware stores the new salt and verifier in NVS). */
    mesh_auth_t builtin;
    uint8_t builtin_salt[16], builtin_ver[32], osalt[16], over[32];
    memset(builtin_salt, 0x5a, sizeof builtin_salt);
    memset(osalt, 2, sizeof osalt);
    mesh_auth_kdf(builtin_salt, "build password", builtin_ver);
    mesh_auth_kdf(osalt, "other password", over);
    mesh_auth_init(&builtin, 7);
    assert(mesh_auth_add_builtin_admin(&builtin, builtin_salt, builtin_ver));
    const mesh_auth_user_t *ba = mesh_auth_user(&builtin, "admin");
    assert(ba && ba->builtin && ba->admin && ba->enabled);
    assert(mesh_auth_provisioned(&builtin));
    memset(random, 7, sizeof random);
    memset(token, 7, sizeof token);
    mesh_auth_new_challenge(&builtin, "admin", random, 100);
    mesh_auth_proof(builtin_ver, random, proof);
    assert(mesh_auth_login(&builtin, "admin", proof, token, 100, &pos) == MESH_AUTH_OK);
    assert(!mesh_auth_remove_user(&builtin, "admin"));
    assert(!mesh_auth_set_enabled(&builtin, "admin", false));
    assert(!mesh_auth_set_admin(&builtin, "admin", false));
    assert(!mesh_auth_set_display(&builtin, "admin", "Root"));
    assert(!mesh_auth_set_enabled(&builtin, "admin", true));
    assert(mesh_auth_add_builtin_admin(&builtin, builtin_salt, builtin_ver));
    assert(mesh_auth_set_verifier(&builtin, "admin", osalt, over));
    assert(memcmp(mesh_auth_user(&builtin, "admin")->verifier, over, sizeof over) == 0);
    /* Changing the password ends its sessions. */
    assert(mesh_auth_sessions_in_use(&builtin) == 0);
    memset(random, 8, sizeof random);
    mesh_auth_new_challenge(&builtin, "admin", random, 200);
    mesh_auth_proof(over, random, proof);
    assert(mesh_auth_login(&builtin, "admin", proof, token, 200, &pos) == MESH_AUTH_OK);
    /* A reboot reloads the stored salt and verifier, not the build default. */
    mesh_auth_t rebooted;
    mesh_auth_init(&rebooted, 7);
    assert(mesh_auth_add_builtin_admin(&rebooted, osalt, over));
    assert(mesh_auth_user(&rebooted, "admin")->builtin);
    assert(memcmp(mesh_auth_user(&rebooted, "admin")->verifier, over, sizeof over) == 0);
    assert(!mesh_auth_set_admin(&builtin, "admin", true));
    assert(!mesh_auth_set_admin(&builtin, "admin", true));
    assert(!mesh_auth_add_user(&builtin, "admin", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "alice", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "bob", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "carol", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "dave", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "eve", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "frank", false, osalt, over));
    assert(mesh_auth_add_user(&builtin, "grace", false, osalt, over));
    assert(!mesh_auth_add_user(&builtin, "heidi", false, osalt, over));
    assert(mesh_auth_name_valid("alice") && !mesh_auth_name_valid("bad name"));
    mesh_auth_init(&builtin, 7);
    assert(mesh_auth_add_builtin_admin(&builtin, builtin_salt, builtin_ver));
    assert(mesh_auth_provisioned(&builtin) && mesh_auth_user(&builtin, "admin")->builtin);

    /* An old stored "admin" account is replaced in place by the built-in one. */
    mesh_auth_t replace;
    mesh_auth_init(&replace, 7);
    assert(mesh_auth_add_user(&replace, "admin", true, osalt, over));
    assert(mesh_auth_add_builtin_admin(&replace, builtin_salt, builtin_ver));
    assert(mesh_auth_user(&replace, "admin")->builtin);
    assert(memcmp(mesh_auth_user(&replace, "admin")->verifier, builtin_ver, sizeof builtin_ver) == 0);

    puts("auth: all checks passed");
    return 0;
}
