#pragma once

#include <core/types.h>

#define BREAK_CVAR_HARD_MAX 256u
#define BREAK_CVAR_NAME_CAPACITY 64u
#define BREAK_CVAR_STRING_CAPACITY 128u
#define BREAK_CVAR_CONFIG_MAX_BYTES (64u * 1024u)
#define BREAK_CVAR_HELP_CAPACITY 128u
#define BREAK_CVAR_FORMAT_CAPACITY 160u

typedef enum BreakCVarStatus {
    BREAK_CVAR_OK = 0,
    BREAK_CVAR_INVALID,
    BREAK_CVAR_OVERLOAD,
    BREAK_CVAR_OOM,
    BREAK_CVAR_REJECTED,
    BREAK_CVAR_FAILED
} BreakCVarStatus;

typedef enum BreakCVarType {
    BREAK_CVAR_BOOL = 1,
    BREAK_CVAR_INT,
    BREAK_CVAR_FLOAT,
    BREAK_CVAR_STRING
} BreakCVarType;

enum {
    BREAK_CVAR_READONLY = 1u << 0,
    BREAK_CVAR_CHEAT = 1u << 1,
    BREAK_CVAR_ARCHIVE = 1u << 3,
    BREAK_CVAR_REQUIRE_RESTART = 1u << 4
};

typedef union BreakCVarValue {
    bool boolean;
    i64 integer;
    f64 number;
    const char *string;
} BreakCVarValue;

typedef struct BreakCVarRegistry BreakCVarRegistry;
typedef void (*BreakCVarChangedFn)(const char *name, void *user);

typedef struct BreakCVarDesc {
    const char *name;
    BreakCVarType type;
    u32 flags;
    BreakCVarValue default_value;
    i64 min_integer;
    i64 max_integer;
    f64 min_number;
    f64 max_number;
    BreakCVarChangedFn changed;
    void *changed_user;
    const char *help;
} BreakCVarDesc;

typedef struct BreakCVarInfo {
    const char *name;
    BreakCVarType type;
    u32 flags;
    const char *help;
    i64 min_integer;
    i64 max_integer;
    f64 min_number;
    f64 max_number;
} BreakCVarInfo;

typedef bool (*BreakCVarVisitFn)(const char *name, void *user);

BreakCVarRegistry *break_cvar_create(u32 capacity);
void break_cvar_destroy(BreakCVarRegistry *registry);
BreakCVarStatus break_cvar_register(BreakCVarRegistry *registry,
                                    const BreakCVarDesc *desc);
BreakCVarStatus break_cvar_get(const BreakCVarRegistry *registry,
                               const char *name, BreakCVarType type,
                               BreakCVarValue *out_value);
BreakCVarStatus break_cvar_set(BreakCVarRegistry *registry, const char *name,
                               BreakCVarValue value, bool allow_cheat);
BreakCVarStatus break_cvar_load(BreakCVarRegistry *registry, const char *path,
                                bool allow_cheat);
BreakCVarStatus break_cvar_save(const BreakCVarRegistry *registry,
                                const char *path);
BreakCVarStatus break_cvar_save_archived(const BreakCVarRegistry *registry,
                                         const char *path);
void break_cvar_lock_startup(BreakCVarRegistry *registry);
bool break_cvar_startup_locked(const BreakCVarRegistry *registry);
bool break_cvar_exists(const BreakCVarRegistry *registry, const char *name);
BreakCVarStatus break_cvar_reset(BreakCVarRegistry *registry, const char *name,
                                 bool allow_cheat);
BreakCVarStatus break_cvar_describe(const BreakCVarRegistry *registry,
                                    const char *name, BreakCVarInfo *out_info);
BreakCVarStatus break_cvar_format(const BreakCVarRegistry *registry,
                                  const char *name, char *buffer,
                                  usize capacity);
/* Parses text by the cfg value rules and sets it, except that bools also
 * accept 1 and 0 here (break_cvar_load takes only true and false). */
BreakCVarStatus break_cvar_parse_set(BreakCVarRegistry *registry,
                                     const char *name, const char *text,
                                     bool allow_cheat);
u32 break_cvar_enumerate(const BreakCVarRegistry *registry, const char *prefix,
                         BreakCVarVisitFn visit, void *user);
/* Parses text the way break_cvar_parse_set does and checks it against the
 * CVar's type and range without setting it. *out_matches (may be NULL) is
 * true when the CVar already holds that value. FAILED for an unknown name. */
BreakCVarStatus break_cvar_check_text(const BreakCVarRegistry *registry,
                                      const char *name, const char *text,
                                      bool *out_matches);
