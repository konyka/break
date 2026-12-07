#pragma once

#include <core/types.h>
#include <system/break_cvar.h>

/* CVar groups (design: docs/superpowers/specs/2026-12-06-cvar-groups-design.md):
 * one INT CVar whose value picks a level, and each level writes a set of
 * member CVars. Owner-thread only, no locks.
 *
 * File format (values follow break_cvar_parse_set, so bools also take 1/0;
 * section names are case-insensitive and may be padded with spaces):
 *   # comment
 *   [default]
 *   = 1                  (optional initial level; default: lowest level)
 *   member.name = value  (every member, with its default value)
 *   [0]
 *   member.name = value  (only members that differ from [default])
 * Levels are 0..BREAK_CVAR_GROUP_MAX_LEVEL; [default] comes first and must
 * name every member any level uses. Setting the group to N writes level N's
 * members, then every other [default] member. A level number between the
 * lowest and highest that has no section writes [default] only.
 *
 * break_cvar forbids registry mutation inside a changed callback, so the
 * group's callback only marks it pending; break_cvar_group_apply_pending
 * performs the writes. Call it after every break_cvar_set or
 * break_cvar_parse_set that may have changed a group, and from a
 * break_console statement hook for console input, so that a later
 * statement still overrides what the group wrote. After a break_cvar_load,
 * or a break_console_apply_args `+name=value` list, that sets both a group
 * and one of its members, the group's write wins.
 *
 * A group may list an earlier group as a member; apply_pending settles the
 * chain in one call. Only levels that have a section are candidates for
 * real_level and KEEP_MEMBERS.
 *
 * Group CVars keep a pointer to their group and break_cvar has no
 * unregister: destroy the set only right before the registry, and do not
 * set a group CVar in between. */

#define BREAK_CVAR_GROUP_MAX_GROUPS 16u
#define BREAK_CVAR_GROUP_MAX_MEMBERS 32u
#define BREAK_CVAR_GROUP_MAX_LEVEL 15
#define BREAK_CVAR_GROUP_MAX_FILE_BYTES (16u * 1024u)

enum {
    /* Register the group without writing members: its value becomes the
     * level the members already match (break_cvar_group_real_level), or
     * the initial level when none matches. */
    BREAK_CVAR_GROUP_KEEP_MEMBERS = 1u << 0
};

typedef struct BreakCVarGroupSet BreakCVarGroupSet;

/* cvars is borrowed and must outlive the set. NULL cvars returns NULL. */
BreakCVarGroupSet *break_cvar_group_set_create(BreakCVarRegistry *cvars);
void break_cvar_group_set_destroy(BreakCVarGroupSet *groups);

/* Parses the group file, registers `name` as an INT CVar ranging over the
 * levels it defines, and applies the initial level (unless KEEP_MEMBERS).
 * On a parse, limit or registration failure nothing is registered and no
 * member changes; error (may be NULL) receives "line N: reason" or a fixed
 * message.
 *   INVALID  NULL argument, bad name or flags, malformed file, or called
 *            inside a changed callback (break_cvar_register refuses then)
 *   FAILED   a member is not registered, or the file cannot be read
 *   OVERLOAD a limit is exceeded or the set is full
 *   REJECTED `name` is already a CVar
 * Members are applied with break_cvar_parse_set (allow_cheat false); a
 * member that already holds its value is skipped (no changed callback), a
 * member that refuses its value keeps its old one, the rest are still
 * written, and the first failure is returned (the group stays registered). */
BreakCVarStatus break_cvar_group_load_memory(BreakCVarGroupSet *groups, const char *name,
                                             const char *text, usize size, u32 flags,
                                             char *error, usize error_capacity);
BreakCVarStatus break_cvar_group_load(BreakCVarGroupSet *groups, const char *name,
                                      const char *path, u32 flags, char *error,
                                      usize error_capacity);

/* Writes the members of every group whose value changed since it was last
 * applied. Returns the first member failure, OK otherwise. load_memory
 * (without KEEP_MEMBERS) and break_cvar_group_apply also run it, so they
 * settle every pending group, not only the one they name. */
BreakCVarStatus break_cvar_group_apply_pending(BreakCVarGroupSet *groups);
/* Rewrites the members for the group's current value, pending or not
 * (setting a group to the value it already has fires no callback). FAILED
 * for an unknown group. */
BreakCVarStatus break_cvar_group_apply(BreakCVarGroupSet *groups, const char *name);

/* The level the members currently match: the group's own value first, then
 * every level from lowest to highest; -1 when none matches or the group is
 * unknown. A level matches when each of its members and each remaining
 * [default] member holds the value the file gives it. Levels without a
 * section are tried only as the group's own value. */
i32 break_cvar_group_real_level(const BreakCVarGroupSet *groups, const char *name);
u32 break_cvar_group_count(const BreakCVarGroupSet *groups);
/* Name of group `index` (load order), NULL past the end. */
const char *break_cvar_group_name(const BreakCVarGroupSet *groups, u32 index);
