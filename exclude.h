/* Copyright (c) 2026 Adrian Lopez

   This software is provided 'as-is', without any express or implied
   warranty. In no event will the authors be held liable for any damages
   arising from the use of this software.

   Permission is granted to anyone to use this software for any purpose,
   including commercial applications, and to alter it and redistribute it
   freely, subject to the following restrictions:

   1. The origin of this software must not be misrepresented; you must not
      claim that you wrote the original software. If you use this software
      in a product, an acknowledgment in the product documentation would be
      appreciated but is not required.
   2. Altered source versions must be plainly marked as such, and must not be
      misrepresented as being the original software.
   3. This notice may not be removed or altered from any source distribution. */

#ifndef EXCLUDE_H
#define EXCLUDE_H

#include <stddef.h>

/* Opaque set of exclusion rules. */
struct exclude_state;

/* Return a new, empty rule set, or 0 on allocation failure. Release it
   with exclude_free. */
struct exclude_state *exclude_new(void);

/* Add an --exclude (negate == 0) or --no-exclude (negate != 0) rule.
   Returns 0 on success, -1 on an empty pattern, -2 on memory or getcwd failure,
   -3 if a ".." component follows a "**" component in a path-relative pattern,
   -4 if the pattern contains an escaped '/' or a '/' inside brackets. */
int exclude_add(struct exclude_state *st, const char *arg, int negate);

/* Return 1 if any exclusion rules have been added. */
int exclude_active(const struct exclude_state *st);

/* Return a newly allocated, lexically normalized absolute form of path
   (no symlink resolution), or 0 on failure. */
char *exclude_abspath(const char *path);

/* Find the rule deciding the entry at abspath: the last rule matching the
   entry or any directory containing it. parent_rule is the rule deciding
   the entry's parent (-1 if none); the result is parent_rule unless a later
   rule matches the entry itself. Returns a rule index, or -1 if no rule
   applies. vis is the offset in abspath where the part of the path given
   on the command line begins (see exclude_check_root); floating patterns
   are only matched against that part. Returns -2 on allocation failure, or
   -3 if parent_rule is neither -1 nor a valid rule index. */
int exclude_check(const struct exclude_state *st, const char *abspath, size_t vis, int isdir, int parent_rule);

/* Return 1 if the rule returned by exclude_check (or exclude_check_root)
   excludes the entry, 0 if the entry is included. */
int exclude_rule_excludes(const struct exclude_state *st, int rule);

/* Find the rule deciding the command-line directory input, whose normalized
   absolute path is absdir. Rules are applied to each directory component
   given in input, from the top down; components not given (such as the
   current directory for a relative input) are not considered. Sets *vis_out
   to the offset in absdir where the given part begins, for use with
   exclude_check. Returns a rule index, -1 if no rule applies, -2 on
   allocation failure, or -3 if exclude_check rejects a rule index. */
int exclude_check_root(const struct exclude_state *st, const char *input, const char *absdir, size_t *vis_out);

/* Return 1 if some --no-exclude rule could decide an entry below absdir,
   whose deciding rule is rule. */
int exclude_may_reinclude_below(const struct exclude_state *st, const char *absdir, int rule);

/* Free st and all of its rules. Does nothing if st is 0. */
void exclude_free(struct exclude_state *st);

#endif
