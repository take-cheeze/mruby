/**
** @file presym_table.h - The presym name table's lookups
**
** See Copyright Notice in mruby.h
*/

/* Pure functions over mruby/presym/table.h's const data (MRuby::Presym writes it), with no mrb_state: src/symbol.c's,
   and in a build without the names in libmruby (MRB_NO_PRESYM_NAMES) src/presym_names.c's. Include table.h first. */

#ifdef MRB_PRESYM_COMPACT
/* PRESYM_COMPACT: presyms are sorted by name and coded in blocks of
   2**MRB_PRESYM_BLOCK_SHIFT (see MRuby::Presym#write_compact_table_header). */
#define PRESYM_HEADER_P(b) ((b) >= 0xc0)

/* Appends code c to buf[n..]. */
static size_t
presym_expand(uint8_t c, char *buf, size_t n)
{
  if (c < MRB_PRESYM_NCHARS) {
    buf[n] = presym_chars[c];
    return n+1;
  }
  c -= MRB_PRESYM_NCHARS;
  const char *t = presym_pair_text + (c ? presym_pair_end[c-1] : 0);
  const char *e = presym_pair_text + presym_pair_end[c];
  while (t < e) buf[n++] = *t++;
  return n;
}

/* Decodes the name at *pp over the previous name of its block in buf, NUL-terminated; returns its length. */
static size_t
presym_decode(const uint8_t **pp, char *buf)
{
  const uint8_t *p = *pp;
  size_t n = *p++ & 0x3f;

  while (!PRESYM_HEADER_P(*p)) n = presym_expand(*p++, buf, n);
  buf[n] = '\0';
  *pp = p;
  return n;
}

/* name against the name at *pp, given buf[0..*mp) == name[0..*mp) and that the
   name at *pp shares at least *mp bytes with the one before it: decoded only up
   to where the two differ, which is all a later name of the block can share with
   it and name both. Returns the sign of name - that name, leaves the shared
   prefix in *mp and *pp at the next name. */
static int
presym_cmp_next(const char *name, size_t len, const uint8_t **pp, char *buf, size_t *mp)
{
  const uint8_t *p = *pp + 1;
  size_t n = *mp, i = *mp;
  int cmp = 0;

  while (!PRESYM_HEADER_P(*p)) {
    n = presym_expand(*p++, buf, n);
    for (; i < n; i++) {
      if (i == len) { cmp = -1; goto done; }
      if (name[i] != buf[i]) { cmp = (uint8_t)name[i] < (uint8_t)buf[i] ? -1 : 1; goto done; }
    }
  }
  cmp = len > n;
 done:
  while (!PRESYM_HEADER_P(*p)) p++;
  *pp = p;
  *mp = i;
  return cmp;
}

/* Front-coded search: the block whose first name is the last <= name, then its
   names. m is the prefix name shares with the name just passed, which is below
   name: a next name sharing more than m with that one is below name too, and
   one sharing less is above it, so only a name sharing exactly m is compared.
   A shared prefix of 63 is a cap (the generator records no more), so a name
   with it is compared from there. */
static mrb_sym
presym_compact_find(const char *name, size_t len)
{
  char buf[MRB_PRESYM_LEN_MAX+1];
  const uint8_t *p;
  size_t lo, hi, m;

  if (len > MRB_PRESYM_LEN_MAX) return 0;
  if (len == 0) {
    lo = 0;
    hi = presym_first_block[1];
  }
  else {
    if ((uint8_t)name[0] >= 0x80) return 0;
    /* the blocks before lo start below name, those from hi above it */
    lo = presym_first_block[(uint8_t)name[0]];
    hi = presym_first_block[(uint8_t)name[0]+1];
  }
  while (lo < hi) {
    size_t mid = lo + (hi-lo)/2;
    p = presym_codes + presym_block_offset[mid];
    m = 0;
    if (presym_cmp_next(name, len, &p, buf, &m) >= 0) lo = mid+1;
    else hi = mid;
  }
  if (lo == 0) return 0;

  mrb_sym idx = (mrb_sym)(lo-1) << MRB_PRESYM_BLOCK_SHIFT;
  mrb_sym end = idx + (1 << MRB_PRESYM_BLOCK_SHIFT);
  if (end > MRB_PRESYM_MAX) end = MRB_PRESYM_MAX;
  p = presym_codes + presym_block_offset[lo-1];
  m = 0;
  for (;;) {
    int cmp = presym_cmp_next(name, len, &p, buf, &m);
    if (cmp == 0) return idx+1;
    if (cmp < 0) return 0;
    for (;;) {
      if (++idx == end) return 0;
      size_t pre = *p & 0x3f;
      if (pre < m) {
        if (pre < 0x3f) return 0;
        m = pre;
      }
      if (pre == m) break;
      for (p++; !PRESYM_HEADER_P(*p); p++)
        ;
    }
  }
}

static size_t
presym_decode_sym(mrb_sym sym, char *buf)
{
  mrb_sym idx = sym-1;
  mrb_sym k = idx >> MRB_PRESYM_BLOCK_SHIFT << MRB_PRESYM_BLOCK_SHIFT;
  const uint8_t *p = presym_codes + presym_block_offset[idx >> MRB_PRESYM_BLOCK_SHIFT];
  size_t len;

  do {
    len = presym_decode(&p, buf);
  } while (k++ < idx);
  return len;
}

#define presym_table_find presym_compact_find

/* The name of presym sym into buf (MRB_PRESYM_LEN_MAX+1 bytes), NUL-terminated; its length. */
static size_t
presym_table_name(mrb_sym sym, char *buf)
{
  return presym_decode_sym(sym, buf);
}
#else
/* Presyms are sorted by (length, name); the names of length L are the
   NUL-terminated run at presym_len_offset[L], indices presym_len_start[L]
   up to presym_len_start[L+1] (see MRuby::Presym#write_table_header). */
static const char*
presym_run_name(size_t len, mrb_sym idx)
{
  return presym_name_blob + presym_len_offset[len] + (idx - presym_len_start[len]) * (len + 1);
}

static mrb_sym
presym_table_find(const char *name, size_t len)
{
  if (len > MRB_PRESYM_LEN_MAX) return 0;

  mrb_sym lo = presym_len_start[len];
  mrb_sym hi = presym_len_start[len+1];
  while (lo < hi) {
    mrb_sym idx = lo + (hi-lo)/2;
    int cmp = memcmp(name, presym_run_name(len, idx), len);
    if (cmp == 0) return idx+1;
    if (cmp < 0) hi = idx;
    else lo = idx+1;
  }
  return 0;
}

static size_t
presym_table_name(mrb_sym sym, char *buf)
{
  mrb_sym idx = sym-1;
  size_t lo = 0, hi = MRB_PRESYM_LEN_MAX;
  /* find the length whose run holds idx: the last len with start <= idx */
  while (lo < hi) {
    size_t len = lo + (hi-lo+1)/2;
    if (presym_len_start[len] <= idx) lo = len;
    else hi = len-1;
  }
  memcpy(buf, presym_run_name(lo, idx), lo + 1);
  return lo;
}
#endif
