/**
** @file mruby/presym/ce.h - A presym name's symbol while compiling (C++)
**
** See Copyright Notice in mruby.h
*/

#ifndef MRUBY_PRESYM_CE_H
#define MRUBY_PRESYM_CE_H

/*
 * MRB_PRESYM_CE("name"): the presym `name` as a compile-time constant, for any presym, including one the MRB_SYM
 * macros cannot spell ("[]=", "$!"). The names (mruby/presym/names.h) are read only while compiling. A name that is
 * not a presym does not compile; the presym scan reads the literal (mruby/presym/scanning.h).
 */

/* mruby.h's declarations are extern "C"; the lookup is a template. */
extern "C++" {

#include <mruby/presym/names.h>

/* Single-return functions (C++11 constexpr, as a firmware's own units may be built). The names are sorted by their
   bytes (MRuby::Presym#write_names_header), so a lookup is a binary search: a compiler's constexpr step limit allows a
   unit many of them. */

/* The order of the NUL-terminated n against name[0..len) (len SIZE_MAX: name up to its NUL): <0, 0 or >0. */
constexpr int
mrb_presym_ce_cmp(const char *n, const char *name, size_t len)
{
  return (len == 0 || (len == (size_t)-1 && *name == '\0'))
    ? (*n == '\0' ? 0 : 1)
    : *n != *name ? ((unsigned char)*n < (unsigned char)*name ? -1 : 1)
    : mrb_presym_ce_cmp(n + 1, name + 1, len == (size_t)-1 ? len : len - 1);
}

constexpr mrb_sym mrb_presym_ce_search(const char *name, size_t len, size_t lo, size_t hi);

/* c: the name at mid against the one looked up */
constexpr mrb_sym
mrb_presym_ce_step(const char *name, size_t len, size_t lo, size_t hi, size_t mid, int c)
{
  return c == 0 ? mrb_presym_ce_syms[mid]
    : c < 0 ? mrb_presym_ce_search(name, len, mid + 1, hi)
    : mrb_presym_ce_search(name, len, lo, mid);
}

constexpr mrb_sym
mrb_presym_ce_search(const char *name, size_t len, size_t lo, size_t hi)
{
  return lo >= hi || !mrb_presym_ce_names[lo + (hi - lo) / 2] ? 0
    : mrb_presym_ce_step(name, len, lo, hi, lo + (hi - lo) / 2,
                         mrb_presym_ce_cmp(mrb_presym_ce_names[lo + (hi - lo) / 2], name, len));
}

constexpr mrb_sym
mrb_presym_ce_find(const char *name)
{
  return mrb_presym_ce_search(name, (size_t)-1, 0, sizeof(mrb_presym_ce_syms) / sizeof(mrb_presym_ce_syms[0]));
}

/* The presym spelled by name[0..len), or 0: for a name inside a longer string ("A::B"). */
constexpr mrb_sym
mrb_presym_ce_find_n(const char *name, size_t len)
{
  return mrb_presym_ce_search(name, len, 0, sizeof(mrb_presym_ce_syms) / sizeof(mrb_presym_ce_syms[0]));
}

template <mrb_sym S>
struct mrb_presym_ce {
  static_assert(S != 0, "MRB_PRESYM_CE: not a presym name");
  static constexpr mrb_sym value = S;
};

}  /* extern "C++" */

#define MRB_PRESYM_CE(name) (mrb_presym_ce<mrb_presym_ce_find(name "")>::value)

#endif  /* MRUBY_PRESYM_CE_H */
