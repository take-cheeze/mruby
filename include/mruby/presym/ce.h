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

/* Single-return functions (C++11 constexpr, as a firmware's own units may be built): the search halves its range, so
   its depth stays at the log of the names. */
constexpr bool
mrb_presym_ce_eq(const char *a, const char *b)
{
  return *a == *b && (*a == '\0' || mrb_presym_ce_eq(a + 1, b + 1));
}

/* name[0..len) is the whole of the NUL-terminated n */
constexpr bool
mrb_presym_ce_eq_n(const char *n, const char *name, size_t len)
{
  return len == 0 ? *n == '\0' : *n == *name && mrb_presym_ce_eq_n(n + 1, name + 1, len - 1);
}

constexpr mrb_sym
mrb_presym_ce_find_in(const char *name, size_t len, bool sized, size_t lo, size_t hi)
{
  return hi - lo == 1
    ? (mrb_presym_ce_names[lo] &&
       (sized ? mrb_presym_ce_eq_n(mrb_presym_ce_names[lo], name, len) : mrb_presym_ce_eq(mrb_presym_ce_names[lo], name))
       ? (mrb_sym)(lo + 1) : 0)
    : (mrb_presym_ce_find_in(name, len, sized, lo, lo + (hi - lo) / 2)
       ? mrb_presym_ce_find_in(name, len, sized, lo, lo + (hi - lo) / 2)
       : mrb_presym_ce_find_in(name, len, sized, lo + (hi - lo) / 2, hi));
}

constexpr mrb_sym
mrb_presym_ce_find(const char *name)
{
  return mrb_presym_ce_find_in(name, 0, false, 0, sizeof(mrb_presym_ce_names) / sizeof(mrb_presym_ce_names[0]));
}

/* The presym spelled by name[0..len), or 0: for a name inside a longer string ("A::B"). */
constexpr mrb_sym
mrb_presym_ce_find_n(const char *name, size_t len)
{
  return mrb_presym_ce_find_in(name, len, true, 0, sizeof(mrb_presym_ce_names) / sizeof(mrb_presym_ce_names[0]));
}

template <mrb_sym S>
struct mrb_presym_ce {
  static_assert(S != 0, "MRB_PRESYM_CE: not a presym name");
  static constexpr mrb_sym value = S;
};

}  /* extern "C++" */

#define MRB_PRESYM_CE(name) (mrb_presym_ce<mrb_presym_ce_find(name "")>::value)

#endif  /* MRUBY_PRESYM_CE_H */
