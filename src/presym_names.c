/*
** presym_names.c - The presym names, for a build without them in libmruby
**
** See Copyright Notice in mruby.h
*/

/* MRB_NO_PRESYM_NAMES leaves the name table out of libmruby (src/symbol.c). A host tool that needs the names (the Wio
   ROM graph's probe, which dumps the classes by name) links this object: symbol.c reaches these two by weak reference,
   so a program that does not link it has no names. The table is the build's own, so a name maps to the same symbol. */

#include <string.h>
#include <mruby.h>

#if defined(MRB_NO_PRESYM_NAMES) && !defined(MRB_PRESYM_SCANNING)
#include <mruby/presym/table.h>
#include "presym_table.h"

/* The presym named name[0..len), or 0. */
MRB_API mrb_sym
mrb_presym_names_find(const char *name, size_t len)
{
  return presym_table_find(name, len);
}

/* The name of presym sym into buf (NUL-terminated); its length, or 0 when it does not fit. */
MRB_API size_t
mrb_presym_names_name(mrb_sym sym, char *buf, size_t size)
{
  char name[MRB_PRESYM_LEN_MAX+1];
  if (sym == 0 || sym > MRB_PRESYM_MAX) return 0;
  size_t len = presym_table_name(sym, name);
  if (len + 1 > size) return 0;
  memcpy(buf, name, len + 1);
  return len;
}
#endif
