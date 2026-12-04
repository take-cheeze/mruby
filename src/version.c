#include <mruby.h>
#include <mruby/variable.h>
#include <mruby/presym.h>

void
mrb_init_version(mrb_state* mrb)
{
  mrb_value mruby_version = mrb_str_new_lit(mrb, MRUBY_VERSION);

  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(RUBY_VERSION), mrb_str_new_lit(mrb, MRUBY_RUBY_VERSION));
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(RUBY_ENGINE), mrb_str_new_lit(mrb, MRUBY_RUBY_ENGINE));
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(RUBY_ENGINE_VERSION), mruby_version);
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(MRUBY_VERSION), mruby_version);
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(MRUBY_RELEASE_NO), mrb_fixnum_value(MRUBY_RELEASE_NO));
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(MRUBY_RELEASE_DATE), mrb_str_new_lit(mrb, MRUBY_RELEASE_DATE));
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(MRUBY_DESCRIPTION), mrb_str_new_lit(mrb, MRUBY_DESCRIPTION));
  mrb_define_const_id(mrb, mrb->object_class, MRB_SYM(MRUBY_COPYRIGHT), mrb_str_new_lit(mrb, MRUBY_COPYRIGHT));
}
