#ifndef MESH_AUTH_H
#define MESH_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Accounts and sessions (MASTERLIST section 8). Portable C: the firmware and
 * the host suite compile this same file, so the verifier, the lockout and the
 * session rules are tested, not just compiled. */

#define MESH_AUTH_MAX_USERS 8
#define MESH_AUTH_MAX_SESSIONS 8
#define MESH_AUTH_WAIT_MAX 3
#define MESH_AUTH_NAME 24
#define MESH_AUTH_DISPLAY 24
#define MESH_AUTH_SALT 16
#define MESH_AUTH_VERIFIER 32
#define MESH_AUTH_CHALLENGE 16
#define MESH_AUTH_TOKEN_CHARS 32
#define MESH_AUTH_PASSWORD_MAX 64

/* shortcut: 10 000 KDF rounds (browser-side cost ~0.2 s), raise it with the
 * client once a login page is allowed to take a second. */
#define MESH_AUTH_ITERATIONS 10000u

#define MESH_AUTH_IDLE_MS (30u * 60u * 1000u)
#define MESH_AUTH_LOCK_MS (5u * 60u * 1000u)
#define MESH_AUTH_FAIL_MAX 5
#define MESH_AUTH_FAIL_SLOTS 8
#define MESH_AUTH_CHALLENGE_MS 60000u
#define MESH_AUTH_WAIT_MS 60000u

typedef struct {
    bool used;
    char name[MESH_AUTH_NAME];
    /* Shown in chat instead of the node's name while this account sends. */
    char display[MESH_AUTH_DISPLAY];
    bool admin;
    bool enabled;
    bool builtin;
    uint8_t salt[MESH_AUTH_SALT];
    uint8_t verifier[MESH_AUTH_VERIFIER];
    /* One challenge slot per account: two users who ask for a challenge in the
     * same minute no longer cancel each other's login. */
    uint8_t challenge[MESH_AUTH_CHALLENGE];
    uint32_t challenge_ms;
    bool challenge_live;
} mesh_auth_user_t;

typedef struct {
    bool used;
    char token[MESH_AUTH_TOKEN_CHARS + 1];
    char user[MESH_AUTH_NAME];
    bool admin;
    uint32_t last_ms;
} mesh_auth_session_t;

/* Failed logins are counted per station and account, so one client cannot
 * lock an account for everyone else. */
typedef struct {
    bool used;
    uint32_t station;
    char name[MESH_AUTH_NAME];
    uint8_t fails;
    uint32_t lock_until;
    uint32_t last_ms;
} mesh_auth_fail_t;

typedef struct {
    mesh_auth_user_t users[MESH_AUTH_MAX_USERS];
    mesh_auth_session_t sessions[MESH_AUTH_MAX_SESSIONS];
    mesh_auth_fail_t failures[MESH_AUTH_FAIL_SLOTS];
    unsigned cap;
    struct {
        bool used;
        char user[MESH_AUTH_NAME];
        uint32_t since_ms;
    } waiting[MESH_AUTH_WAIT_MAX];
} mesh_auth_t;

typedef enum {
    MESH_AUTH_OK = 0,
    MESH_AUTH_BAD,          /* unknown user or wrong proof */
    MESH_AUTH_LOCKED,       /* 5 failures, locked for 5 minutes */
    MESH_AUTH_NO_CHALLENGE, /* no live challenge for this user */
    MESH_AUTH_QUEUED,       /* every session taken; caller waits */
    MESH_AUTH_FULL          /* waiting queue full too */
} mesh_auth_result_t;

void mesh_auth_sha256(const uint8_t *data, size_t length, uint8_t out[32]);

/* Find a user by name in the auth store. Returns NULL if not found. */
mesh_auth_user_t *mesh_auth_find(mesh_auth_t *auth, const char *name);

/* verifier = SHA256^n(salt || password). The password never leaves the client:
 * the browser computes this and posts only the result. */
void mesh_auth_kdf(const uint8_t salt[MESH_AUTH_SALT], const char *password, uint8_t out[MESH_AUTH_VERIFIER]);

/* proof = HMAC-SHA256(verifier, challenge). */
void mesh_auth_proof(const uint8_t verifier[MESH_AUTH_VERIFIER],
                     const uint8_t challenge[MESH_AUTH_CHALLENGE],
                     uint8_t out[32]);

void mesh_auth_init(mesh_auth_t *auth, unsigned session_cap);
/* Changes the cap at runtime, clamped to 4-8. Lowering it closes the sessions
 * that sat in slots which no longer exist; returns the cap actually applied. */
unsigned mesh_auth_set_cap(mesh_auth_t *auth, unsigned session_cap);
bool mesh_auth_name_valid(const char *name);
/* Built-in admin is present on every boot and cannot be removed, disabled,
 * demoted, or have its display name changed. Its password can change; the
 * firmware persists that change and factory reset restores the build default. */
bool mesh_auth_add_builtin_admin(mesh_auth_t *auth, const uint8_t salt[MESH_AUTH_SALT],
                                 const uint8_t verifier[MESH_AUTH_VERIFIER]);
bool mesh_auth_add_user(mesh_auth_t *auth, const char *name, bool admin,
                        const uint8_t salt[MESH_AUTH_SALT], const uint8_t verifier[MESH_AUTH_VERIFIER]);
const mesh_auth_user_t *mesh_auth_user(const mesh_auth_t *auth, const char *name);
const mesh_auth_user_t *mesh_auth_user_at(const mesh_auth_t *auth, unsigned index);
/* True when at least one enabled admin exists. */
bool mesh_auth_provisioned(const mesh_auth_t *auth);

/* Admin user management. The last admin cannot be removed: with no admin left
 * the only way back in would be the physical first-claim. Both calls end that
 * account's sessions, so a compromised login dies with the change. */
bool mesh_auth_remove_user(mesh_auth_t *auth, const char *name);
/* Disable/re-enable, promote/demote, and the per-account chat name. A disabled
 * account cannot log in, a role change ends that account's sessions, and the
 * last enabled admin can be neither disabled nor demoted. */
bool mesh_auth_set_enabled(mesh_auth_t *auth, const char *name, bool enabled);
bool mesh_auth_set_admin(mesh_auth_t *auth, const char *name, bool admin);
bool mesh_auth_set_display(mesh_auth_t *auth, const char *name, const char *display);
bool mesh_auth_set_verifier(mesh_auth_t *auth, const char *name,
                            const uint8_t salt[MESH_AUTH_SALT], const uint8_t verifier[MESH_AUTH_VERIFIER]);

void mesh_auth_new_challenge(mesh_auth_t *auth, const char *name,
                             const uint8_t random[MESH_AUTH_CHALLENGE], uint32_t now_ms);

/* Consumes the challenge, then either opens a session, or queues the caller.
 * `queue_position` is 1-based and only set for MESH_AUTH_QUEUED. The station
 * (client address) separates the failure counters; mesh_auth_login uses 0. */
mesh_auth_result_t mesh_auth_login_station(mesh_auth_t *auth, const char *name, const uint8_t proof[32],
                                           const uint8_t token[16], uint32_t station, uint32_t now_ms,
                                           unsigned *queue_position);
mesh_auth_result_t mesh_auth_login(mesh_auth_t *auth, const char *name, const uint8_t proof[32],
                                   const uint8_t token[16], uint32_t now_ms, unsigned *queue_position);
/* True while this station is locked out for this name; retry_ms gets the wait. */
bool mesh_auth_login_locked(const mesh_auth_t *auth, const char *name, uint32_t station,
                            uint32_t now_ms, uint32_t *retry_ms);

/* True when the token names a live session; refreshes its idle timer. */
bool mesh_auth_session(mesh_auth_t *auth, const char *token, uint32_t now_ms,
                       bool *admin, char user[MESH_AUTH_NAME]);
/* Same lookup without refreshing the idle timer: a status poll must not keep an
 * abandoned session alive. */
bool mesh_auth_peek(mesh_auth_t *auth, const char *token, uint32_t now_ms,
                    bool *admin, char user[MESH_AUTH_NAME]);
void mesh_auth_logout(mesh_auth_t *auth, const char *token);
void mesh_auth_purge(mesh_auth_t *auth, uint32_t now_ms);
unsigned mesh_auth_sessions_in_use(const mesh_auth_t *auth);

#endif
