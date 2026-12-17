/*
 * glob.h - wildcard matching and file globbing.
 *
 * '*' matches any run of characters, '?' one character. In file globs
 * they stay within one path segment, and a "**" segment matches zero or
 * more directories. Names starting with '.' only match a pattern that
 * starts with '.'.
 */
#ifndef HXCI_GLOB_H
#define HXCI_GLOB_H

#include "util.h"

int hx_glob_match(const char *pattern, const char *text, int nocase);
int hx_glob_has_wild(const char *pattern);

/*
 * Adds the paths matching pattern (relative to root, or absolute) to
 * presults as new strings; the result is sorted and has no duplicates.
 */
void hx_glob_expand(const char *root, const char *pattern, hx_vec *presults);

#endif
