#include "system/break_cvar_group.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CVAR_GROUP_LEVELS (BREAK_CVAR_GROUP_MAX_LEVEL + 1)

typedef struct CVarGroupMember {
    char name[BREAK_CVAR_NAME_CAPACITY];
    char default_text[BREAK_CVAR_STRING_CAPACITY];
    /* Per level: the text to write, or "" when the level uses the default.
     * has_level marks which entries are set. */
    char level_text[CVAR_GROUP_LEVELS][BREAK_CVAR_STRING_CAPACITY];
    bool has_level[CVAR_GROUP_LEVELS];
} CVarGroupMember;

typedef struct CVarGroup {
    char name[BREAK_CVAR_NAME_CAPACITY];
    CVarGroupMember members[BREAK_CVAR_GROUP_MAX_MEMBERS];
    u32 member_count;
    bool level_defined[CVAR_GROUP_LEVELS];
    i32 min_level;
    i32 max_level;
    bool pending;
} CVarGroup;

struct BreakCVarGroupSet {
    BreakCVarRegistry *cvars;
    CVarGroup *groups[BREAK_CVAR_GROUP_MAX_GROUPS];
    u32 group_count;
};

static void set_error(char *error, usize capacity, const char *format, ...) {
    if (error == NULL || capacity == 0u) return;
    va_list args;
    va_start(args, format);
    (void)vsnprintf(error, capacity, format, args);
    va_end(args);
}

BreakCVarGroupSet *break_cvar_group_set_create(BreakCVarRegistry *cvars) {
    if (cvars == NULL) return NULL;
    BreakCVarGroupSet *groups = (BreakCVarGroupSet *)calloc(1u, sizeof(*groups));
    if (groups != NULL) groups->cvars = cvars;
    return groups;
}

void break_cvar_group_set_destroy(BreakCVarGroupSet *groups) {
    if (groups == NULL) return;
    for (u32 i = 0u; i < groups->group_count; ++i) free(groups->groups[i]);
    free(groups);
}

static void trim(const char **start, usize *length) {
    while (*length > 0u && ((*start)[0] == ' ' || (*start)[0] == '\t')) {
        (*start)++;
        (*length)--;
    }
    while (*length > 0u && ((*start)[*length - 1u] == ' ' || (*start)[*length - 1u] == '\t' ||
                            (*start)[*length - 1u] == '\r')) {
        (*length)--;
    }
}

static bool copy_text(char *out, usize capacity, const char *start, usize length) {
    if (length >= capacity) return false;
    memcpy(out, start, length);
    out[length] = '\0';
    return true;
}

static CVarGroupMember *find_member(CVarGroup *group, const char *name) {
    for (u32 i = 0u; i < group->member_count; ++i) {
        if (strcmp(group->members[i].name, name) == 0) return &group->members[i];
    }
    return NULL;
}

static bool label_is_default(const char *label) {
    static const char kDefault[] = "default";
    for (usize i = 0u; i < 7u; ++i) {
        char c = label[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != kDefault[i]) return false;
    }
    return true;
}

/* Parses a decimal level 0..MAX_LEVEL; false otherwise. */
static bool parse_level(const char *text, usize length, i32 *out) {
    if (length == 0u || length > 2u) return false;
    i32 value = 0;
    for (usize i = 0u; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        value = value * 10 + (text[i] - '0');
    }
    if (value > BREAK_CVAR_GROUP_MAX_LEVEL) return false;
    *out = value;
    return true;
}

/* break_cvar's name rule (cvar_name_valid), used only to tell a malformed
 * member name apart from a bad value in the error text. */
static bool member_name_well_formed(const char *name) {
    char c = name[0];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')) return false;
    for (const char *at = name + 1; *at; at++) {
        c = *at;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '.' || c == '-'))
            return false;
    }
    return true;
}

static BreakCVarStatus parse_group(const BreakCVarRegistry *cvars, const char *name,
                                   const char *text, usize size, CVarGroup *group,
                                   i32 *out_initial, char *error, usize capacity) {
    const char *cursor = text;
    const char *end = text + size;
    u32 line_number = 0u;
    i32 section = -2; /* -2 none yet, -1 [default], 0.. a level */
    u32 default_line = 0u;
    bool have_initial = false;
    i32 initial = 0;
    u32 initial_line = 0u;
    group->min_level = -1;
    group->max_level = -1;
    while (cursor < end) {
        const char *start = cursor;
        const char *newline = (const char *)memchr(cursor, '\n', (usize)(end - cursor));
        usize length = (usize)((newline != NULL ? newline : end) - start);
        cursor = newline != NULL ? newline + 1 : end;
        ++line_number;
        if (memchr(start, '\0', length) != NULL) {
            set_error(error, capacity, "line %u: bad line", line_number);
            return BREAK_CVAR_INVALID;
        }
        trim(&start, &length);
        if (length == 0u || start[0] == '#') continue;
        if (start[0] == '[') {
            if (length < 3u || start[length - 1u] != ']') {
                set_error(error, capacity, "line %u: bad section", line_number);
                return BREAK_CVAR_INVALID;
            }
            const char *label = start + 1;
            usize label_length = length - 2u;
            trim(&label, &label_length);
            if (label_length == 7u && label_is_default(label)) {
                if (section != -2) {
                    set_error(error, capacity, "line %u: bad section", line_number);
                    return BREAK_CVAR_INVALID;
                }
                section = -1;
                default_line = line_number;
                continue;
            }
            if (section == -2) {
                set_error(error, capacity, "line %u: missing [default]", line_number);
                return BREAK_CVAR_INVALID;
            }
            i32 level;
            if (!parse_level(label, label_length, &level)) {
                set_error(error, capacity, "line %u: bad section", line_number);
                return BREAK_CVAR_INVALID;
            }
            if (group->level_defined[level]) {
                set_error(error, capacity, "line %u: duplicate level %d", line_number, level);
                return BREAK_CVAR_INVALID;
            }
            group->level_defined[level] = true;
            if (group->min_level < 0 || level < group->min_level) group->min_level = level;
            if (level > group->max_level) group->max_level = level;
            section = level;
            continue;
        }
        if (section == -2) {
            set_error(error, capacity, "line %u: missing [default]", line_number);
            return BREAK_CVAR_INVALID;
        }
        const char *equals = (const char *)memchr(start, '=', length);
        if (equals == NULL) {
            set_error(error, capacity, "line %u: bad line", line_number);
            return BREAK_CVAR_INVALID;
        }
        const char *key = start;
        usize key_length = (usize)(equals - start);
        const char *value = equals + 1;
        usize value_length = length - key_length - 1u;
        trim(&key, &key_length);
        trim(&value, &value_length);
        if (key_length == 0u) {
            if (section != -1) {
                set_error(error, capacity, "line %u: = only in [default]", line_number);
                return BREAK_CVAR_INVALID;
            }
            if (have_initial) {
                set_error(error, capacity, "line %u: duplicate initial level", line_number);
                return BREAK_CVAR_INVALID;
            }
            if (!parse_level(value, value_length, &initial)) {
                set_error(error, capacity, "line %u: bad initial level", line_number);
                return BREAK_CVAR_INVALID;
            }
            have_initial = true;
            initial_line = line_number;
            continue;
        }
        char member_name[BREAK_CVAR_NAME_CAPACITY];
        char member_text[BREAK_CVAR_STRING_CAPACITY];
        if (!copy_text(member_name, sizeof(member_name), key, key_length)) {
            set_error(error, capacity, "line %u: bad line", line_number);
            return BREAK_CVAR_INVALID;
        }
        if (strcmp(member_name, name) == 0) {
            set_error(error, capacity, "line %u: a group cannot contain itself", line_number);
            return BREAK_CVAR_INVALID;
        }
        if (!copy_text(member_text, sizeof(member_text), value, value_length)) {
            set_error(error, capacity, "line %u: bad value for %s", line_number, member_name);
            return BREAK_CVAR_INVALID;
        }
        BreakCVarStatus check = break_cvar_check_text(cvars, member_name, member_text, NULL);
        if (check == BREAK_CVAR_FAILED) {
            set_error(error, capacity, "line %u: unknown cvar %s", line_number, member_name);
            return BREAK_CVAR_FAILED;
        }
        if (check != BREAK_CVAR_OK && !member_name_well_formed(member_name)) {
            set_error(error, capacity, "line %u: bad cvar name %s", line_number, member_name);
            return BREAK_CVAR_INVALID;
        }
        if (check != BREAK_CVAR_OK) {
            set_error(error, capacity, "line %u: bad value for %s", line_number, member_name);
            return BREAK_CVAR_INVALID;
        }
        CVarGroupMember *member = find_member(group, member_name);
        if (section == -1) {
            if (member != NULL) {
                set_error(error, capacity, "line %u: duplicate %s", line_number, member_name);
                return BREAK_CVAR_INVALID;
            }
            if (group->member_count == BREAK_CVAR_GROUP_MAX_MEMBERS) {
                set_error(error, capacity, "line %u: too many members", line_number);
                return BREAK_CVAR_OVERLOAD;
            }
            member = &group->members[group->member_count++];
            memcpy(member->name, member_name, sizeof(member_name));
            memcpy(member->default_text, member_text, sizeof(member_text));
        } else {
            if (member == NULL) {
                set_error(error, capacity, "line %u: %s is not in [default]", line_number,
                          member_name);
                return BREAK_CVAR_INVALID;
            }
            if (member->has_level[section]) {
                set_error(error, capacity, "line %u: duplicate %s", line_number, member_name);
                return BREAK_CVAR_INVALID;
            }
            member->has_level[section] = true;
            memcpy(member->level_text[section], member_text, sizeof(member_text));
        }
    }
    if (section == -2) {
        set_error(error, capacity, "line 1: missing [default]");
        return BREAK_CVAR_INVALID;
    }
    if (group->min_level < 0) {
        set_error(error, capacity, "line %u: no level", default_line);
        return BREAK_CVAR_INVALID;
    }
    if (!have_initial) {
        initial = group->min_level;
    } else if (initial < group->min_level || initial > group->max_level) {
        set_error(error, capacity, "line %u: initial level %d is not between %d and %d",
                  initial_line, initial, group->min_level, group->max_level);
        return BREAK_CVAR_INVALID;
    }
    *out_initial = initial;
    return BREAK_CVAR_OK;
}

static const char *member_text(const CVarGroupMember *member, i64 level) {
    if (level >= 0 && level <= BREAK_CVAR_GROUP_MAX_LEVEL && member->has_level[level])
        return member->level_text[level];
    return member->default_text;
}

static bool level_matches(const BreakCVarGroupSet *groups, const CVarGroup *group, i64 level) {
    for (u32 i = 0u; i < group->member_count; ++i) {
        bool matches = false;
        const CVarGroupMember *member = &group->members[i];
        if (break_cvar_check_text(groups->cvars, member->name, member_text(member, level),
                                  &matches) != BREAK_CVAR_OK ||
            !matches) {
            return false;
        }
    }
    return true;
}

static BreakCVarStatus apply_level(BreakCVarGroupSet *groups, CVarGroup *group, i64 level) {
    BreakCVarStatus first = BREAK_CVAR_OK;
    /* Level members first, then the [default] members that level leaves alone
     * (the reference engine order). */
    for (int pass = 0; pass < 2; ++pass) {
        for (u32 i = 0u; i < group->member_count; ++i) {
            const CVarGroupMember *member = &group->members[i];
            bool in_level = level >= 0 && level <= BREAK_CVAR_GROUP_MAX_LEVEL &&
                            member->has_level[level];
            if (in_level != (pass == 0)) continue;
            /* A member that already holds the value is left alone: no
             * changed callback, and a READONLY member at its value is fine. */
            bool matches = false;
            const char *value_text = member_text(member, level);
            BreakCVarStatus status =
                break_cvar_check_text(groups->cvars, member->name, value_text, &matches);
            if (status == BREAK_CVAR_OK && matches) continue;
            status = break_cvar_parse_set(groups->cvars, member->name, value_text, false);
            if (status != BREAK_CVAR_OK && first == BREAK_CVAR_OK) first = status;
        }
    }
    group->pending = false;
    return first;
}

static void group_changed(const char *name, void *user) {
    (void)name;
    ((CVarGroup *)user)->pending = true;
}

static bool name_valid(const char *name) {
    /* break_cvar_check_text rejects malformed names the same way register
     * does; this only screens NULL and length before copying. */
    return name != NULL && name[0] != '\0' && strlen(name) < BREAK_CVAR_NAME_CAPACITY;
}

BreakCVarStatus break_cvar_group_load_memory(BreakCVarGroupSet *groups, const char *name,
                                             const char *text, usize size, u32 flags,
                                             char *error, usize error_capacity) {
    if (error != NULL && error_capacity > 0u) error[0] = '\0';
    if (groups == NULL || !name_valid(name) || (text == NULL && size > 0u) ||
        (flags & ~(u32)BREAK_CVAR_GROUP_KEEP_MEMBERS) != 0u) {
        set_error(error, error_capacity, "invalid argument");
        return BREAK_CVAR_INVALID;
    }
    if (size > BREAK_CVAR_GROUP_MAX_FILE_BYTES) {
        set_error(error, error_capacity, "file too large");
        return BREAK_CVAR_OVERLOAD;
    }
    if (break_cvar_exists(groups->cvars, name)) {
        set_error(error, error_capacity, "%s is already a cvar", name);
        return BREAK_CVAR_REJECTED;
    }
    if (groups->group_count == BREAK_CVAR_GROUP_MAX_GROUPS) {
        set_error(error, error_capacity, "too many groups");
        return BREAK_CVAR_OVERLOAD;
    }
    CVarGroup *group = (CVarGroup *)calloc(1u, sizeof(*group));
    if (group == NULL) {
        set_error(error, error_capacity, "out of memory");
        return BREAK_CVAR_OOM;
    }
    i32 initial = 0;
    BreakCVarStatus status = parse_group(groups->cvars, name, text != NULL ? text : "", size,
                                         group, &initial, error, error_capacity);
    if (status != BREAK_CVAR_OK) {
        free(group);
        return status;
    }
    memcpy(group->name, name, strlen(name) + 1u);
    i64 value = initial;
    if ((flags & BREAK_CVAR_GROUP_KEEP_MEMBERS) != 0u && !level_matches(groups, group, initial)) {
        for (i32 level = group->min_level; level <= group->max_level; ++level) {
            if (group->level_defined[level] && level_matches(groups, group, level)) {
                value = level;
                break;
            }
        }
    }
    BreakCVarDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.name = group->name;
    desc.type = BREAK_CVAR_INT;
    desc.min_integer = group->min_level;
    desc.max_integer = group->max_level;
    desc.default_value.integer = value;
    desc.changed = group_changed;
    desc.changed_user = group;
    desc.help = "cvar group: each level sets a group of cvars";
    status = break_cvar_register(groups->cvars, &desc);
    if (status != BREAK_CVAR_OK) {
        set_error(error, error_capacity, "cannot register %s", name);
        free(group);
        return status;
    }
    groups->groups[groups->group_count++] = group;
    if ((flags & BREAK_CVAR_GROUP_KEEP_MEMBERS) != 0u) return BREAK_CVAR_OK;
    status = apply_level(groups, group, value);
    BreakCVarStatus nested = break_cvar_group_apply_pending(groups);
    if (status == BREAK_CVAR_OK) status = nested;
    if (status != BREAK_CVAR_OK) set_error(error, error_capacity, "a member refused its value");
    return status;
}

BreakCVarStatus break_cvar_group_load(BreakCVarGroupSet *groups, const char *name,
                                      const char *path, u32 flags, char *error,
                                      usize error_capacity) {
    if (error != NULL && error_capacity > 0u) error[0] = '\0';
    if (groups == NULL || path == NULL) {
        set_error(error, error_capacity, "invalid argument");
        return BREAK_CVAR_INVALID;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        set_error(error, error_capacity, "cannot read %s", path);
        return BREAK_CVAR_FAILED;
    }
    char *bytes = (char *)malloc(BREAK_CVAR_GROUP_MAX_FILE_BYTES + 1u);
    if (bytes == NULL) {
        fclose(file);
        set_error(error, error_capacity, "out of memory");
        return BREAK_CVAR_OOM;
    }
    usize size = fread(bytes, 1u, BREAK_CVAR_GROUP_MAX_FILE_BYTES + 1u, file);
    bool failed = ferror(file) != 0;
    fclose(file);
    BreakCVarStatus status;
    if (failed) {
        set_error(error, error_capacity, "cannot read %s", path);
        status = BREAK_CVAR_FAILED;
    } else {
        status = break_cvar_group_load_memory(groups, name, bytes, size, flags, error,
                                              error_capacity);
    }
    free(bytes);
    return status;
}

static BreakCVarStatus apply_current(BreakCVarGroupSet *groups, CVarGroup *group) {
    BreakCVarValue value;
    if (break_cvar_get(groups->cvars, group->name, BREAK_CVAR_INT, &value) != BREAK_CVAR_OK) {
        group->pending = false;
        return BREAK_CVAR_FAILED;
    }
    return apply_level(groups, group, value.integer);
}

BreakCVarStatus break_cvar_group_apply_pending(BreakCVarGroupSet *groups) {
    if (groups == NULL) return BREAK_CVAR_INVALID;
    BreakCVarStatus first = BREAK_CVAR_OK;
    /* A group may be a member of a later group, so applying one can make an
     * earlier one pending again. Members must already exist when a group is
     * loaded, so there are no cycles and group_count rounds always settle. */
    for (u32 round = 0u; round <= groups->group_count; ++round) {
        bool any = false;
        for (u32 i = 0u; i < groups->group_count; ++i) {
            CVarGroup *group = groups->groups[i];
            if (!group->pending) continue;
            any = true;
            BreakCVarStatus status = apply_current(groups, group);
            if (status != BREAK_CVAR_OK && first == BREAK_CVAR_OK) first = status;
        }
        if (!any) break;
    }
    return first;
}

static const CVarGroup *find_group(const BreakCVarGroupSet *groups, const char *name) {
    if (groups == NULL || name == NULL) return NULL;
    for (u32 i = 0u; i < groups->group_count; ++i) {
        if (strcmp(groups->groups[i]->name, name) == 0) return groups->groups[i];
    }
    return NULL;
}

i32 break_cvar_group_real_level(const BreakCVarGroupSet *groups, const char *name) {
    const CVarGroup *group = find_group(groups, name);
    BreakCVarValue value;
    if (group == NULL ||
        break_cvar_get(groups->cvars, group->name, BREAK_CVAR_INT, &value) != BREAK_CVAR_OK) {
        return -1;
    }
    if (level_matches(groups, group, value.integer)) return (i32)value.integer;
    for (i32 level = group->min_level; level <= group->max_level; ++level) {
        if (level != value.integer && group->level_defined[level] &&
            level_matches(groups, group, level)) {
            return level;
        }
    }
    return -1;
}

u32 break_cvar_group_count(const BreakCVarGroupSet *groups) {
    return groups != NULL ? groups->group_count : 0u;
}

const char *break_cvar_group_name(const BreakCVarGroupSet *groups, u32 index) {
    if (groups == NULL || index >= groups->group_count) return NULL;
    return groups->groups[index]->name;
}

BreakCVarStatus break_cvar_group_apply(BreakCVarGroupSet *groups, const char *name) {
    if (groups == NULL || name == NULL) return BREAK_CVAR_INVALID;
    for (u32 i = 0u; i < groups->group_count; ++i) {
        if (strcmp(groups->groups[i]->name, name) == 0) {
            BreakCVarStatus status = apply_current(groups, groups->groups[i]);
            BreakCVarStatus nested = break_cvar_group_apply_pending(groups);
            return status != BREAK_CVAR_OK ? status : nested;
        }
    }
    return BREAK_CVAR_FAILED;
}
