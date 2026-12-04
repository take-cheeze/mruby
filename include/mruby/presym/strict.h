/**
** @file mruby/presym/strict.h - Names as compile-time symbols (MRB_NO_PRESYM_NAMES, C++)
**
** See Copyright Notice in mruby.h
*/

#ifndef MRUBY_PRESYM_STRICT_H
#define MRUBY_PRESYM_STRICT_H

/*
 * A build without presym names (MRB_NO_PRESYM_NAMES, src/symbol.c) cannot intern a name at run time. In C++, the APIs
 * that take a name take it as a literal and look it up while compiling (MRB_PRESYM_CE): a name that is not a presym,
 * or one that is not a constant, does not compile. The same names as the scanning macros (mruby/presym/scanning.h).
 */

#include <mruby/presym/ce.h>


#undef mrb_intern_lit
#define mrb_intern_lit(mrb, name) ((void)(mrb), MRB_PRESYM_CE(name))
#define mrb_intern_cstr(mrb, name) ((void)(mrb), MRB_PRESYM_CE(name))
#define mrb_define_method(mrb, c, name, ...) mrb_define_method_id(mrb, c, MRB_PRESYM_CE(name), __VA_ARGS__)
#define mrb_define_class_method(mrb, c, name, ...) mrb_define_class_method_id(mrb, c, MRB_PRESYM_CE(name), __VA_ARGS__)
#define mrb_define_singleton_method(mrb, c, name, ...) \
  mrb_define_singleton_method_id(mrb, c, MRB_PRESYM_CE(name), __VA_ARGS__)
#define mrb_define_class(mrb, name, s) mrb_define_class_id(mrb, MRB_PRESYM_CE(name), s)
#define mrb_define_class_under(mrb, o, name, s) mrb_define_class_under_id(mrb, o, MRB_PRESYM_CE(name), s)
#define mrb_define_module(mrb, name) mrb_define_module_id(mrb, MRB_PRESYM_CE(name))
#define mrb_define_module_under(mrb, o, name) mrb_define_module_under_id(mrb, o, MRB_PRESYM_CE(name))
#define mrb_define_module_function(mrb, c, name, ...) \
  mrb_define_module_function_id(mrb, c, MRB_PRESYM_CE(name), __VA_ARGS__)
#define mrb_define_const(mrb, c, name, v) mrb_define_const_id(mrb, c, MRB_PRESYM_CE(name), v)
#define mrb_define_global_const(mrb, name, v) mrb_define_const_id(mrb, (mrb)->object_class, MRB_PRESYM_CE(name), v)
#define mrb_define_alias(mrb, c, a, b) mrb_define_alias_id(mrb, c, MRB_PRESYM_CE(a), MRB_PRESYM_CE(b))
#define mrb_class_get(mrb, name) mrb_class_get_id(mrb, MRB_PRESYM_CE(name))
#define mrb_class_get_under(mrb, outer, name) mrb_class_get_under_id(mrb, outer, MRB_PRESYM_CE(name))
#define mrb_module_get(mrb, name) mrb_module_get_id(mrb, MRB_PRESYM_CE(name))
#define mrb_module_get_under(mrb, outer, name) mrb_module_get_under_id(mrb, outer, MRB_PRESYM_CE(name))
#define mrb_funcall(mrb, v, name, ...) mrb_funcall_id(mrb, v, MRB_PRESYM_CE(name), __VA_ARGS__)

#endif  /* MRUBY_PRESYM_STRICT_H */
