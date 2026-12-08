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

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fnmatch.h>
#include "exclude.h"

struct exclude_rule
{
  char *pattern;    /* normalized pattern */
  int negate;       /* --no-exclude */
  int anchored;     /* pattern is an absolute path */
  int has_slash;    /* floating pattern containing '/' */
  int dironly;      /* pattern ended in '/' */
  int globstar;     /* pattern has a "**" component (anchored or has_slash) */
  char *segbuf;     /* globstar only: copy of pattern split at '/' */
  char **segs;      /* globstar only: pattern components */
  size_t nsegs;
};

struct exclude_state {
  struct exclude_rule *rules;
  size_t rule_count;
  size_t rule_capacity;
};

struct exclude_state *exclude_new(void)
{
  return (struct exclude_state*) calloc(1, sizeof(struct exclude_state));
}

/* Lexically normalize path: collapse repeated slashes, drop "." segments
   and, if resolve_dotdot is set, resolve ".." against the preceding
   segment. A leading '/' is preserved. Returns newly allocated string.
   A ".." cannot be resolved against a "**" segment (which stands for any
   number of components); when err is not null (path is a pattern), 0 is
   returned in that case and *err is set to 1. When up_out is not null on
   a relative path, *up_out counts leading ".." segments that exceed the
   path's own segments instead of dropping them. */
static char *normalize_internal(const char *path, int resolve_dotdot, int *err, size_t *up_out)
{
  size_t len = strlen(path);
  char *out;
  size_t o = 0;
  size_t i = 0;
  int absolute = path[0] == '/';

  if (up_out != 0)
    *up_out = 0;

  out = (char*) malloc(len + 2);
  if (out == 0)
    return 0;

  if (absolute)
    out[o++] = '/';

  while (i < len)
  {
    size_t start, seglen;

    while (i < len && path[i] == '/')
      ++i;

    start = i;
    while (i < len && path[i] != '/')
      ++i;
    seglen = i - start;

    if (seglen == 0)
      break;

    if (seglen == 1 && path[start] == '.')
      continue;

    if (resolve_dotdot && seglen == 2 && path[start] == '.' && path[start+1] == '.')
    {
      /* remove the previous segment, if any */
      size_t floor = absolute ? 1 : 0;

      if (o > floor)
      {
        size_t segstart = o;

        while (segstart > floor && out[segstart-1] != '/')
          --segstart;

        if (err != 0 && o - segstart == 2 && out[segstart] == '*' && out[segstart+1] == '*')
        {
          free(out);
          *err = 1;
          return 0;
        }

        o = segstart;
        if (o > floor)
          --o; /* remove separator */
      }
      else if (!absolute && up_out != 0)
      {
        ++(*up_out);
      }
      continue;
    }

    if (o > 0 && out[o-1] != '/')
      out[o++] = '/';

    memcpy(out + o, path + start, seglen);
    o += seglen;
  }

  out[o] = '\0';

  return out;
}

static char *normalize(const char *path, int resolve_dotdot, int *err)
{
  return normalize_internal(path, resolve_dotdot, err, 0);
}

static char *get_cwd(void)
{
  char *cwd;
  size_t size = 256;

  for (;;)
  {
    cwd = (char*) malloc(size);
    if (cwd == 0)
      return 0;

    if (getcwd(cwd, size) != 0)
      return cwd;

    free(cwd);

    if (errno != ERANGE)
      return 0;

    size *= 2;
  }
}

/* Resolve relative-anchored pattern path against the current working
   directory. Leading ".." segments pop components from cwd (without
   rejecting a literal "**" directory in cwd), and glob metacharacters
   in the remaining cwd prefix are backslash-escaped so they match
   literally. */
static char *anchored_rel_pattern(const char *path, int *err)
{
  size_t up = 0;
  char *rel;
  char *cwd;
  size_t cwdlen;
  size_t extra = 0;
  size_t i;
  size_t o = 0;
  size_t rellen;
  char *out;

  rel = normalize_internal(path, 1, err, &up);
  if (rel == 0)
    return 0;

  cwd = get_cwd();
  if (cwd == 0)
  {
    free(rel);
    return 0;
  }

  cwdlen = strlen(cwd);
  while (up > 0 && cwdlen > 1)
  {
    while (cwdlen > 1 && cwd[cwdlen-1] == '/')
      --cwdlen;
    while (cwdlen > 1 && cwd[cwdlen-1] != '/')
      --cwdlen;
    --up;
  }
  if (cwdlen > 1 && cwd[cwdlen-1] == '/')
    --cwdlen;
  cwd[cwdlen] = '\0';

  for (i = 0; i < cwdlen; ++i)
  {
    if (cwd[i] == '*' || cwd[i] == '?' || cwd[i] == '[' || cwd[i] == '\\')
      ++extra;
  }

  rellen = strlen(rel);
  out = (char*) malloc(cwdlen + extra + 1 + rellen + 1);
  if (out == 0)
  {
    free(cwd);
    free(rel);
    return 0;
  }

  for (i = 0; i < cwdlen; ++i)
  {
    if (cwd[i] == '*' || cwd[i] == '?' || cwd[i] == '[' || cwd[i] == '\\')
      out[o++] = '\\';
    out[o++] = cwd[i];
  }

  if (rellen > 0)
  {
    if (o > 0 && out[o-1] != '/')
      out[o++] = '/';
    memcpy(out + o, rel, rellen);
    o += rellen;
  }

  out[o] = '\0';

  free(cwd);
  free(rel);

  return out;
}

char *exclude_abspath(const char *path)
{
  char *cwd;
  char *joined;
  char *result;

  if (path[0] == '/')
    return normalize(path, 1, 0);

  cwd = get_cwd();
  if (cwd == 0)
    return 0;

  joined = (char*) malloc(strlen(cwd) + strlen(path) + 2);
  if (joined == 0)
  {
    free(cwd);
    return 0;
  }

  strcpy(joined, cwd);
  strcat(joined, "/");
  strcat(joined, path);

  result = normalize(joined, 1, 0);

  free(joined);
  free(cwd);

  return result;
}

static int is_relative_anchor(const char *p)
{
  return strcmp(p, ".") == 0 || strcmp(p, "..") == 0 ||
    strncmp(p, "./", 2) == 0 || strncmp(p, "../", 3) == 0;
}

static int is_globstar(const char *seg)
{
  return seg[0] == '*' && seg[1] == '*' && seg[2] == '\0';
}

/* Split rule->pattern into rule->segs, collapsing consecutive "**"
   components, and set rule->globstar if any component is "**".
   Returns 0 on success, -2 on allocation failure. */
static int split_globstar(struct exclude_rule *rule)
{
  const char *p;
  char *s;
  size_t maxsegs = 1;
  size_t n = 0;
  int found = 0;

  rule->globstar = 0;
  rule->segbuf = 0;
  rule->segs = 0;
  rule->nsegs = 0;

  if (!rule->anchored && !rule->has_slash)
    return 0;

  /* quick scan for a "**" component */
  for (p = rule->pattern; *p != '\0'; ++p)
  {
    if ((p == rule->pattern || p[-1] == '/') && p[0] == '*' && p[1] == '*' &&
        (p[2] == '/' || p[2] == '\0'))
      found = 1;

    if (*p == '/')
      ++maxsegs;
  }

  if (!found)
    return 0;

  rule->segbuf = strdup(rule->pattern);
  if (rule->segbuf == 0)
    return -2;

  rule->segs = (char**) malloc(maxsegs * sizeof(char*));
  if (rule->segs == 0)
  {
    free(rule->segbuf);
    rule->segbuf = 0;
    return -2;
  }

  s = rule->segbuf;
  while (*s != '\0')
  {
    char *seg;

    while (*s == '/')
      ++s;

    if (*s == '\0')
      break;

    seg = s;
    while (*s != '\0' && *s != '/')
      ++s;

    if (*s == '/')
      *s++ = '\0';

    if (is_globstar(seg) && n > 0 && is_globstar(rule->segs[n-1]))
      continue;

    rule->segs[n++] = seg;
  }

  rule->nsegs = n;
  rule->globstar = 1;

  return 0;
}

/* Return 1 if arg contains an escaped '/' or a '/' inside a bracket
   expression. File names cannot contain '/', so such patterns are never
   useful, and they would be split inconsistently into path components. */
static int has_bad_slash(const char *arg)
{
  const char *p = arg;
  int bracket_escape = -1;

  while (*p != '\0')
  {
    if (*p == '\\')
    {
      if (p[1] == '/')
        return 1;

      if (p[1] == '\0')
        return 0;

      p += 2;
      continue;
    }

    if (*p == '[')
    {
      const char *q = p + 1;
      int slash = 0;
      int closed = 0;

      if (*q == '!' || *q == '^')
        ++q;

      if (*q == ']')
        ++q; /* literal ']' at start of bracket expression */

      while (*q != '\0')
      {
        if (*q == ']')
        {
          closed = 1;
          break;
        }

        if (*q == '\\' && q[1] != '\0')
        {
          if (bracket_escape < 0)
            bracket_escape = (fnmatch("[\\]]", "]", 0) == 0);

          if (bracket_escape)
          {
            if (q[1] == '/')
              slash = 1;
            q += 2;
            continue;
          }
        }

        if (*q == '[' && (q[1] == ':' || q[1] == '=' || q[1] == '.'))
        {
          /* character class, equivalence class or collating symbol */
          char delim = q[1];
          const char *r = q + 2;
          int subslash = 0;

          while (*r != '\0' && !(r[0] == delim && r[1] == ']'))
          {
            if (*r == '/')
              subslash = 1;
            ++r;
          }

          if (*r != '\0')
          {
            if (subslash)
              slash = 1;
            q = r + 2;
            continue;
          }
        }

        if (*q == '/')
          slash = 1;

        ++q;
      }

      if (closed)
      {
        if (slash)
          return 1;

        p = q + 1;
        continue;
      }

      /* unterminated: '[' is an ordinary character */
    }

    ++p;
  }

  return 0;
}

int exclude_add(struct exclude_state *st, const char *arg, int negate)
{
  int err = 0;
  struct exclude_rule rule;
  struct exclude_rule *newrules;
  char *trimmed;
  size_t len;

  len = strlen(arg);
  if (len == 0)
    return -1;

  if (has_bad_slash(arg))
    return -4;

  trimmed = strdup(arg);
  if (trimmed == 0)
    return -2;

  rule.dironly = 0;
  for (;;)
  {
    if (len > 1 && trimmed[len-1] == '/')
    {
      trimmed[--len] = '\0';
      rule.dironly = 1;
    }
    else if (len >= 2 && trimmed[len-2] == '/' && trimmed[len-1] == '.')
    {
      len -= (len == 2) ? 1 : 2; /* preserve leading '/' for "/." */
      trimmed[len] = '\0';
      rule.dironly = 1;
    }
    else
      break;
  }

  rule.negate = negate;
  rule.anchored = trimmed[0] == '/' || is_relative_anchor(trimmed);

  if (rule.anchored)
  {
    if (trimmed[0] == '/')
      rule.pattern = normalize(trimmed, 1, &err);
    else
      rule.pattern = anchored_rel_pattern(trimmed, &err);
  }
  else
  {
    rule.pattern = normalize(trimmed, 0, 0);
  }

  free(trimmed);

  if (rule.pattern == 0)
    return err ? -3 : -2;

  if (rule.pattern[0] == '\0')
  {
    free(rule.pattern);
    return -1;
  }

  rule.has_slash = !rule.anchored && strchr(rule.pattern, '/') != 0;

  if (split_globstar(&rule) != 0)
  {
    free(rule.pattern);
    return -2;
  }

  if (st->rule_count == st->rule_capacity)
  {
    size_t newcapacity = st->rule_capacity ? st->rule_capacity * 2 : 8;

    newrules = (struct exclude_rule*) realloc(st->rules, newcapacity * sizeof(struct exclude_rule));
    if (newrules == 0)
    {
      free(rule.segs);
      free(rule.segbuf);
      free(rule.pattern);
      return -2;
    }

    st->rules = newrules;
    st->rule_capacity = newcapacity;
  }

  st->rules[st->rule_count++] = rule;

  return 0;
}

int exclude_active(const struct exclude_state *st)
{
  return st->rule_count > 0;
}

struct path_seg
{
  const char *s;
  size_t len;
};

/* Match a single pattern component against a path segment slice.
   Returns 1 on match, 0 on mismatch, -2 on allocation failure. */
static int seg_matches_pat(const char *pat, struct path_seg seg)
{
  char stackbuf[256];
  char *buf = stackbuf;
  int matched;

  if (seg.len >= sizeof(stackbuf))
  {
    buf = (char*) malloc(seg.len + 1);
    if (buf == 0)
      return -2;
  }

  memcpy(buf, seg.s, seg.len);
  buf[seg.len] = '\0';

  matched = (fnmatch(pat, buf, 0) == 0);

  if (buf != stackbuf)
    free(buf);

  return matched;
}

/* Match pattern components against path components. A "**" component
   matches zero or more path components, or one or more when it is the
   last pattern component. Returns 1 on match, 0 on mismatch, -2 on
   allocation failure. */
static int match_segs(char **pat, size_t np, const struct path_seg *path, size_t ns)
{
  size_t pi = 0;
  size_t si = 0;
  size_t star_pi = (size_t) -1;
  size_t star_si = 0;

  while (si < ns)
  {
    if (pi < np && is_globstar(pat[pi]))
    {
      if (pi == np - 1)
        return 1; /* trailing "**" matches the remaining >= 1 components */

      star_pi = pi++;
      star_si = si;
      continue;
    }

    if (pi < np)
    {
      int m = seg_matches_pat(pat[pi], path[si]);
      if (m < 0)
        return m;
      if (m)
      {
        ++pi;
        ++si;
        continue;
      }
    }

    if (star_pi != (size_t) -1)
    {
      pi = star_pi + 1;
      si = ++star_si;
    }
    else
    {
      return 0;
    }
  }

  while (pi < np && is_globstar(pat[pi]))
  {
    if (pi == np - 1)
      return 0; /* trailing "**" requires >= 1 component */
    ++pi;
  }

  return pi == np;
}

static int globstar_matches(const struct exclude_rule *rule, const char *abspath, size_t vis)
{
  struct path_seg stack_comps[64];
  struct path_seg *comps = stack_comps;
  size_t cap = sizeof(stack_comps) / sizeof(stack_comps[0]);
  size_t n = 0;
  size_t first = 0;
  size_t i;
  const char *s = abspath;
  int result = 0;

  while (*s != '\0')
  {
    const char *start;

    while (*s == '/')
      ++s;

    if (*s == '\0')
      break;

    start = s;
    while (*s != '\0' && *s != '/')
      ++s;

    if (n == cap)
    {
      size_t newcap = cap * 2;
      struct path_seg *newcomps;

      if (comps == stack_comps)
      {
        newcomps = (struct path_seg*) malloc(newcap * sizeof(struct path_seg));
        if (newcomps != 0)
          memcpy(newcomps, stack_comps, n * sizeof(struct path_seg));
      }
      else
      {
        newcomps = (struct path_seg*) realloc(comps, newcap * sizeof(struct path_seg));
      }

      if (newcomps == 0)
      {
        if (comps != stack_comps)
          free(comps);
        return -2;
      }

      comps = newcomps;
      cap = newcap;
    }

    if ((size_t) (start - abspath) < vis)
      ++first;

    comps[n].s = start;
    comps[n].len = (size_t) (s - start);
    ++n;
  }

  if (rule->anchored)
  {
    result = match_segs(rule->segs, rule->nsegs, comps, n);
  }
  else
  {
    /* try every suffix of the visible part of the path */
    for (i = first; i < n && result == 0; ++i)
      result = match_segs(rule->segs, rule->nsegs, comps + i, n - i);
  }

  if (comps != stack_comps)
    free(comps);

  return result;
}

/* vis is the offset in abspath where the part of the path given on the
   command line begins; floating rules only see that part. */
static int rule_matches(const struct exclude_rule *rule, const char *abspath, size_t vis, int isdir)
{
  const char *p;

  if (rule->dironly && !isdir)
    return 0;

  if (rule->globstar)
    return globstar_matches(rule, abspath, vis);

  if (rule->anchored)
    return fnmatch(rule->pattern, abspath, FNM_PATHNAME) == 0;

  if (rule->has_slash)
  {
    /* try every visible suffix of abspath starting at a component boundary */
    for (p = abspath + vis; *p != '\0'; ++p)
    {
      if ((p == abspath || p[-1] == '/') && *p != '/')
      {
        if (fnmatch(rule->pattern, p, FNM_PATHNAME) == 0)
          return 1;
      }
    }

    return 0;
  }

  p = strrchr(abspath, '/');
  p = p ? p + 1 : abspath;

  /* the final component must exist (abspath is not "/") and be visible */
  if (*p == '\0' || (size_t) (p - abspath) < vis)
    return 0;

  return fnmatch(rule->pattern, p, 0) == 0;
}

int exclude_check(const struct exclude_state *st, const char *abspath, size_t vis, int isdir, int parent_rule)
{
  int x;

  if (parent_rule < -1 || (parent_rule >= 0 && (size_t) parent_rule >= st->rule_count))
    return -3;

  /* only rules later than the one deciding the parent can take over */
  for (x = (int) st->rule_count - 1; x > parent_rule; --x)
  {
    int m = rule_matches(&st->rules[x], abspath, vis, isdir);

    if (m < 0)
      return m;

    if (m)
      return x;
  }

  return parent_rule;
}

int exclude_rule_excludes(const struct exclude_state *st, int rule)
{
  return rule >= 0 && !st->rules[rule].negate;
}

int exclude_check_root(const struct exclude_state *st, const char *input, const char *absdir, size_t *vis_out)
{
  char *buf;
  char *rel;
  size_t k = 0;
  size_t vis;
  size_t i;
  int status = -1;

  /* find where the visible part (the components given in input) begins */
  if (input[0] == '/')
  {
    vis = 0;
  }
  else
  {
    /* normalizing a relative path drops leading "." and ".." segments,
       leaving the components that name the trailing part of absdir */
    rel = normalize(input, 1, 0);
    if (rel == 0)
      return -2;

    for (i = 0; rel[i] != '\0'; ++i)
    {
      if (i == 0 || rel[i-1] == '/')
        ++k;
    }

    free(rel);

    vis = strlen(absdir);
    while (k > 0 && vis > 0)
    {
      /* move vis back to the start of the previous component */
      while (vis > 0 && absdir[vis-1] == '/')
        --vis;
      while (vis > 0 && absdir[vis-1] != '/')
        --vis;
      --k;
    }
  }

  *vis_out = vis;

  buf = strdup(absdir);
  if (buf == 0)
    return -2;

  /* each visible proper ancestor of absdir, from the top down */
  if (input[0] == '/' && strcmp(absdir, "/") != 0)
    status = exclude_check(st, "/", vis, 1, status);

  for (i = vis; status >= -1 && buf[i] != '\0'; ++i)
  {
    if (buf[i] == '/' && i > vis)
    {
      buf[i] = '\0';
      status = exclude_check(st, buf, vis, 1, status);
      buf[i] = '/';
    }
  }

  if (status >= -1)
    status = exclude_check(st, absdir, vis, 1, status);

  free(buf);

  return status;
}

/* Extract the next path component from *s into a newly allocated string,
   advancing *s past it. Returns 0 at end of path or on allocation failure
   (setting *oom in the latter case). */
static char *next_component(const char **s, int *oom)
{
  const char *start;
  char *component;
  size_t len;

  while (**s == '/')
    ++*s;

  if (**s == '\0')
    return 0;

  start = *s;
  while (**s != '\0' && **s != '/')
    ++*s;

  len = *s - start;

  component = (char*) malloc(len + 1);
  if (component == 0)
  {
    *oom = 1;
    return 0;
  }

  memcpy(component, start, len);
  component[len] = '\0';

  return component;
}

/* Return 1 if anchored pattern could match some path strictly below absdir. */
static int pattern_may_match_below(const char *pattern, const char *absdir)
{
  const char *p = pattern;
  const char *d = absdir;
  char *pc;
  char *dc;
  int oom = 0;
  int result;

  for (;;)
  {
    dc = next_component(&d, &oom);
    if (oom)
      return 1; /* be conservative */

    if (dc == 0)
    {
      /* directory exhausted; pattern must have components left */
      pc = next_component(&p, &oom);
      if (oom)
        return 1;

      result = pc != 0;
      free(pc);
      return result;
    }

    pc = next_component(&p, &oom);
    if (pc == 0)
    {
      free(dc);
      return oom ? 1 : 0;
    }

    if (is_globstar(pc))
    {
      /* "**" can match any number of components below this point */
      free(pc);
      free(dc);
      return 1;
    }

    result = fnmatch(pc, dc, 0) == 0;

    free(pc);
    free(dc);

    if (!result)
      return 0;
  }
}

int exclude_may_reinclude_below(const struct exclude_state *st, const char *absdir, int rule)
{
  size_t x;

  /* an entry below absdir is decided by rule or by a later rule */
  for (x = (size_t) (rule + 1); x < st->rule_count; ++x)
  {
    if (!st->rules[x].negate)
      continue;

    if (!st->rules[x].anchored)
      return 1;

    if (pattern_may_match_below(st->rules[x].pattern, absdir))
      return 1;
  }

  return 0;
}

void exclude_free(struct exclude_state *st)
{
  size_t x;

  if (st == 0)
    return;

  for (x = 0; x < st->rule_count; ++x)
  {
    free(st->rules[x].pattern);
    free(st->rules[x].segs);
    free(st->rules[x].segbuf);
  }

  free(st->rules);
  free(st);
}
