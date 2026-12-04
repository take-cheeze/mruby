/*
** symbol.c - Symbol class
**
** See Copyright Notice in mruby.h
*/

#include <string.h>
#include <mruby.h>
#include <mruby/string.h>
#include <mruby/dump.h>
#include <mruby/class.h>
#include <mruby/proc.h>
#include <mruby/array.h>
#include <mruby/internal.h>

#ifndef MRB_PRESYM_SCANNING
/* #define MRB_PRESYM_LEN_MAX                              */
/* const uint16_t presym_len_start[MRB_PRESYM_LEN_MAX+2]  */
/* const uint32_t presym_len_offset[MRB_PRESYM_LEN_MAX+1] */
/* const char presym_name_blob[]                          */
/* or, with MRB_PRESYM_COMPACT, the coded table below     */
# include <mruby/presym/table.h>
#endif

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

/* The decoded names, sorted by symbol: each is in the symbol pool after its
   16-bit symbol (write_compact_table_header keeps MRB_PRESYM_MAX below 2**16),
   so a name a caller keeps stays valid until mrb_free_symtbl. */
struct presym_names {
  size_t n, capa;
  const char *names[];
};

static uint16_t
presym_names_key(const char *name)
{
  uint16_t key;
  memcpy(&key, name - sizeof(key), sizeof(key));
  return key;
}

static char* sym_pool_alloc(mrb_state *mrb, size_t size);

/* The cached name of presym sym, or NULL with *posp where it would go. */
static const char*
presym_cached(mrb_state *mrb, mrb_sym sym, size_t *posp)
{
  struct presym_names *t = (struct presym_names*)mrb->presym_names;
  size_t lo = 0, hi = t ? t->n : 0;

  while (lo < hi) {
    size_t mid = lo + (hi-lo)/2;
    uint16_t key = presym_names_key(t->names[mid]);
    if (key == sym) return t->names[mid];
    if (key < sym) lo = mid+1;
    else hi = mid;
  }
  *posp = lo;
  return NULL;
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

static const char*
presym_cache(mrb_state *mrb, mrb_sym sym, size_t pos, const char *name, size_t len)
{
  struct presym_names *t = (struct presym_names*)mrb->presym_names;

  if (!t || t->n == t->capa) {
    size_t n = t ? t->n : 0;
    size_t capa = t ? t->capa + t->capa/2 + 8 : 32;
    t = (struct presym_names*)mrb_realloc(mrb, t, sizeof(*t) + capa * sizeof(t->names[0]));
    t->n = n;
    t->capa = capa;
    mrb->presym_names = t;
  }
  uint16_t key = (uint16_t)sym;
  char *s = sym_pool_alloc(mrb, sizeof(key) + len + 1);
  memcpy(s, &key, sizeof(key));
  memcpy(s + sizeof(key), name, len + 1);
  memmove(&t->names[pos+1], &t->names[pos], (t->n - pos) * sizeof(t->names[0]));
  t->names[pos] = s + sizeof(key);
  t->n++;
  return s + sizeof(key);
}

/* With tmp (MRB_SYM_TMP_LEN bytes), a name not cached yet is decoded there instead. */
static const char*
presym_compact_sym2name(mrb_state *mrb, mrb_sym sym, char *tmp, mrb_int *lenp)
{
  if (sym > MRB_PRESYM_MAX) return NULL;

  size_t pos;
  const char *name = presym_cached(mrb, sym, &pos);
  if (name) {
    if (lenp) *lenp = (mrb_int)strlen(name);
    return name;
  }
  char buf[MRB_PRESYM_LEN_MAX+1];
  size_t len = presym_decode_sym(sym, buf);
  if (lenp) *lenp = (mrb_int)len;
  if (tmp && len < MRB_SYM_TMP_LEN) return (const char*)memcpy(tmp, buf, len + 1);
  return presym_cache(mrb, sym, pos, buf, len);
}

/* own names, so coverage tools merging a plain and a compact build see two functions */
#define presym_find presym_compact_find
#define presym_sym2name presym_compact_sym2name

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
presym_find(const char *name, size_t len)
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

static const char*
presym_sym2name(mrb_state *mrb, mrb_sym sym, char *tmp, mrb_int *lenp)
{
  (void)mrb; (void)tmp;
  if (sym > MRB_PRESYM_MAX) return NULL;

  mrb_sym idx = sym-1;
  size_t lo = 0, hi = MRB_PRESYM_LEN_MAX;
  /* find the length whose run holds idx: the last len with start <= idx */
  while (lo < hi) {
    size_t len = lo + (hi-lo+1)/2;
    if (presym_len_start[len] <= idx) lo = len;
    else hi = len-1;
  }
  if (lenp) *lenp = (mrb_int)lo;
  return presym_run_name(lo, idx);
}

#endif  /* MRB_PRESYM_COMPACT */

/* ------------------------------------------------------ */

#ifndef MRB_NO_RUNTIME_SYMBOLS
/* LSB pointer tagging for literal flags */
#define SYMTBL_LITERAL_FLAG ((uintptr_t)1)

/* Extract clean pointer for memory operations */
static inline const char*
symtbl_get_ptr(const char *tagged_ptr)
{
  return (const char*)((uintptr_t)tagged_ptr & ~SYMTBL_LITERAL_FLAG);
}

/* Check if symbol is literal by testing LSB */
static inline mrb_bool
symtbl_is_literal(const char *tagged_ptr)
{
  return ((uintptr_t)tagged_ptr & SYMTBL_LITERAL_FLAG) != 0;
}

/* Create tagged pointer for literal string - with alignment verification */
static inline const char*
symtbl_tag_literal(const char *ptr)
{
  mrb_assert(((uintptr_t)ptr & 1) == 0);  /* Assert alignment */
  return (const char*)((uintptr_t)ptr | SYMTBL_LITERAL_FLAG);
}
#endif

static void
sym_validate_len(mrb_state *mrb, size_t len)
{
  if (len >= UINT16_MAX) {
    mrb_raise(mrb, E_ARGUMENT_ERROR, "symbol length too long");
  }
}

/* Chunk-based string pool for heap-allocated symbol names */
#ifndef MRB_SYM_POOL_CHUNK_SIZE
#define MRB_SYM_POOL_CHUNK_SIZE 4096
#endif

struct sym_pool_chunk {
  struct sym_pool_chunk *next;
  size_t used;
  char buf[];  /* flexible array */
};

static char*
sym_pool_alloc(mrb_state *mrb, size_t size)
{
  /* round up to even size to keep pointers even-aligned (LSB tagging) */
  size_t asize = (size + 1) & ~(size_t)1;
  struct sym_pool_chunk *chunk = (struct sym_pool_chunk*)mrb->sym_pool;
  if (chunk && chunk->used + asize <= MRB_SYM_POOL_CHUNK_SIZE) {
    char *p = chunk->buf + chunk->used;
    chunk->used += asize;
    return p;
  }
  size_t csize = asize > MRB_SYM_POOL_CHUNK_SIZE ? asize : MRB_SYM_POOL_CHUNK_SIZE;
  chunk = (struct sym_pool_chunk*)mrb_malloc(mrb,
    offsetof(struct sym_pool_chunk, buf) + csize);
  chunk->next = (struct sym_pool_chunk*)mrb->sym_pool;
  chunk->used = asize;
  mrb->sym_pool = (void*)chunk;
  return chunk->buf;
}

/* Hash table for symbols (allocated on demand when symbols exceed threshold) */
struct mrb_sym_hash_table {
  mrb_sym *symlink;         /* symlink[i]: the previous symbol in i's bucket, 0 at the end of the chain */
  mrb_sym *buckets;         /* the newest symbol of each bucket */
  uint32_t mask;            /* number of buckets - 1 (a power of two); grown with the number of symbols */
};

#ifdef MRB_USE_ALL_SYMBOLS
# define SYMBOL_INLINE_P(sym) FALSE
# define sym_inline_pack(name, len) 0
# define sym_inline_unpack(sym, buf, lenp) NULL
#else
# define SYMBOL_INLINE_P(sym) ((sym) >= (1<<20))

static const char pack_table[] = "_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

static mrb_sym
sym_inline_pack(const char *name, size_t len)
{
  const size_t pack_length_max = 4;
  mrb_sym sym = 0;

  if (len > pack_length_max) return 0; /* too long */
  if (len == 0) return 0; /* empty string */
  for (size_t i=0; i<len; i++) {
    char c = name[i];
    if (c == 0) return 0;       /* NUL in name */
    const char *p = strchr(pack_table, (int)c);
    if (p == 0) return 0;       /* non alnum char */

    uint32_t bits = (uint32_t)(p - pack_table)+1;
    sym |= bits<<(20-i*6);
  }
  mrb_assert(SYMBOL_INLINE_P(sym));
  return sym;
}

static const char*
sym_inline_unpack(mrb_sym sym, char *buf, mrb_int *lenp)
{
  const size_t pack_length_max = 4;
  size_t i;

  mrb_assert(SYMBOL_INLINE_P(sym));

  for (i=0; i<pack_length_max; i++) {
    uint32_t bits = sym>>(20-i*6) & 0x3f;
    if (bits == 0) break;
    buf[i] = pack_table[bits-1];
  }
  buf[i] = '\0';
  if (lenp) *lenp = i;
  return buf;
}
#endif

#ifndef MRB_NO_RUNTIME_SYMBOLS
/* Check if using hash table mode */
static inline mrb_bool
using_hash_table(mrb_state *mrb)
{
  return mrb->symhash != NULL;
}

static mrb_bool
sym_check(mrb_state *mrb, const char *name, size_t len, mrb_sym i)
{
  const char *tagged_ptr = mrb->symtbl[i];
  const char *symname = symtbl_get_ptr(tagged_ptr);  /* Untag for access */
  size_t symlen;

  if (symtbl_is_literal(tagged_ptr)) {
    symlen = strlen(symname);
  }
  else {
    /* length in BER */
    const uint8_t *p = (const uint8_t*)symname;
    symlen = mrb_packed_int_decode(p, &p);
    symname = (const char*)p;
  }
  if (len == symlen && memcmp(symname, name, len) == 0) {
    return TRUE;
  }
  return FALSE;
}

static mrb_sym
find_symbol_linear(mrb_state *mrb, const char *name, size_t len)
{
  mrb_sym i;

  for (i = 1; i <= mrb->symidx; i++) {
    if (sym_check(mrb, name, len, i)) {
      return (i + MRB_PRESYM_MAX);
    }
  }
  return 0;
}

static mrb_sym
find_symbol_hash(mrb_state *mrb, const char *name, size_t len, uint32_t *hashp)
{
  mrb_sym i;
  uint32_t hash;
  struct mrb_sym_hash_table *ht = mrb->symhash;

  hash = mrb_byte_hash((const uint8_t*)name, len);
  if (hashp) *hashp = hash;

  for (i = ht->buckets[hash & ht->mask]; i != 0; i = ht->symlink[i]) {
    if (sym_check(mrb, name, len, i)) {
      return (i+MRB_PRESYM_MAX);
    }
  }
  return 0;
}
#endif /* !MRB_NO_RUNTIME_SYMBOLS */

static mrb_sym
find_symbol(mrb_state *mrb, const char *name, size_t len, uint32_t *hashp)
{
  mrb_sym i;

  /* presym */
  i = presym_find(name, len);
  if (i > 0) return i;

  /* inline symbol */
  i = sym_inline_pack(name, len);
  if (i > 0) return i;

#ifdef MRB_NO_RUNTIME_SYMBOLS
  (void)mrb;
  (void)hashp;
  return 0;
#else
  if (using_hash_table(mrb)) {
    /* Hash table mode - O(1) average case */
    return find_symbol_hash(mrb, name, len, hashp);
  }
  else {
    /* Linear mode - O(n) but fast for small n */
    if (hashp) *hashp = mrb_byte_hash((const uint8_t*)name, len);
    return find_symbol_linear(mrb, name, len);
  }
#endif
}

#ifndef MRB_NO_RUNTIME_SYMBOLS

/* Hash value of the name of symbol i (1-origin index into symtbl) */
static uint32_t
sym_name_hash(mrb_state *mrb, mrb_sym i)
{
  const char *tagged_ptr = mrb->symtbl[i];
  const char *name = symtbl_get_ptr(tagged_ptr);
  size_t len;

  if (symtbl_is_literal(tagged_ptr)) {
    len = strlen(name);
  }
  else {
    const uint8_t *p = (const uint8_t*)name;
    len = mrb_packed_int_decode(p, &p);
    name = (const char*)p;
  }
  return mrb_byte_hash((const uint8_t*)name, len);
}

/* (Re)build the buckets of ht with nbuckets (a power of two) from every symbol interned so far */
static void
sym_hash_rebuild(mrb_state *mrb, struct mrb_sym_hash_table *ht, uint32_t nbuckets)
{
  mrb_sym i;

  mrb_free(mrb, ht->buckets);
  ht->buckets = (mrb_sym*)mrb_calloc(mrb, nbuckets, sizeof(mrb_sym));
  ht->mask = nbuckets - 1;
  for (i = 1; i <= mrb->symidx; i++) {
    uint32_t b = sym_name_hash(mrb, i) & ht->mask;
    ht->symlink[i] = ht->buckets[b];
    ht->buckets[b] = i;
  }
}

static void
migrate_to_hash_table(mrb_state *mrb)
{
  struct mrb_sym_hash_table *ht;

  mrb_assert(mrb->symhash == NULL);
  mrb_assert(mrb->symidx >= MRB_SYMBOL_LINEAR_THRESHOLD);

  /* Allocate hash table structure */
  ht = (struct mrb_sym_hash_table*)mrb_calloc(mrb, 1, sizeof(struct mrb_sym_hash_table));
  ht->symlink = (mrb_sym*)mrb_calloc(mrb, mrb->symcapa, sizeof(mrb_sym));
  ht->buckets = NULL;
  mrb->symhash = ht;
  sym_hash_rebuild(mrb, ht, 256);
}

static mrb_sym
sym_intern_common(mrb_state *mrb, const char *name, size_t len, mrb_bool lit)
{
  mrb_sym sym;

  sym = mrb->symidx + 1;
  if (mrb->symcapa <= sym) {
    size_t symcapa = mrb->symcapa;
    if (symcapa == 0) symcapa = 100;
    else symcapa = (size_t)(symcapa * 6 / 5);
    mrb->symtbl = (const char**)mrb_realloc(mrb, (void*)mrb->symtbl, sizeof(char*)*symcapa);
    if (using_hash_table(mrb)) {
      struct mrb_sym_hash_table *ht = mrb->symhash;
      ht->symlink = (mrb_sym*)mrb_realloc(mrb, ht->symlink, sizeof(mrb_sym)*symcapa);
    }
    mrb->symcapa = symcapa;
  }

  lit = lit || mrb_ro_data_p(name);
  if (lit && name[len] == 0 && strlen(name) == len) {
    if (((uintptr_t)name & 1) != 0) {
      /* Fallback: unaligned literal, allocate heap copy */
      goto heap_allocation;
    }
    mrb->symtbl[sym] = symtbl_tag_literal(name);
  }
  else {
  heap_allocation:;
    /* Always heap-allocate when not explicitly literal */
    uint32_t ulen = (uint32_t)len;
    size_t ilen = mrb_packed_int_len(ulen);
    char *p = sym_pool_alloc(mrb, len+ilen+1);
    mrb_packed_int_encode(ulen, (uint8_t*)p);
    memcpy(p+ilen, name, len);
    p[ilen+len] = 0;
    mrb->symtbl[sym] = p;  /* Untagged = heap */
  }

  mrb->symidx = sym;
  return sym;
}

static mrb_sym
sym_intern_linear_mode(mrb_state *mrb, const char *name, size_t len, mrb_bool lit)
{
  mrb_sym sym = sym_intern_common(mrb, name, len, lit);
  return (sym+MRB_PRESYM_MAX);
}

static mrb_sym
sym_intern_hash_mode(mrb_state *mrb, const char *name, size_t len, mrb_bool lit)
{
  mrb_sym sym = sym_intern_common(mrb, name, len, lit);
  struct mrb_sym_hash_table *ht = mrb->symhash;

  /* Keep chains short: about two symbols per bucket at most. The rebuild links sym too (it is in symtbl already). */
  if (mrb->symidx > 2 * (size_t)(ht->mask + 1) && ht->mask < (UINT32_MAX >> 2)) {
    sym_hash_rebuild(mrb, ht, (ht->mask + 1) * 4);
  }
  else {
    uint32_t b = mrb_byte_hash((const uint8_t*)name, len) & ht->mask;
    ht->symlink[sym] = ht->buckets[b];
    ht->buckets[b] = sym;
  }

  return (sym+MRB_PRESYM_MAX);
}
#endif /* !MRB_NO_RUNTIME_SYMBOLS */

static mrb_sym
sym_intern(mrb_state *mrb, const char *name, size_t len, mrb_bool lit)
{
  mrb_sym sym;

  sym_validate_len(mrb, len);
  sym = find_symbol(mrb, name, len, NULL);
  if (sym > 0) return sym;

#ifdef MRB_NO_RUNTIME_SYMBOLS
  (void)lit;
  mrb_raisef(mrb, E_RUNTIME_ERROR, "cannot intern dynamic symbol: %S", mrb_str_new(mrb, name, len));
  return 0;
#else
  /* Check if we need to migrate to hash table */
  if (!using_hash_table(mrb) && mrb->symidx >= MRB_SYMBOL_LINEAR_THRESHOLD) {
    migrate_to_hash_table(mrb);
  }

  /* Add new symbol using current mode */
  if (using_hash_table(mrb)) {
    return sym_intern_hash_mode(mrb, name, len, lit);
  }
  else {
    return sym_intern_linear_mode(mrb, name, len, lit);
  }
#endif
}

/*
 * Interns a string, creating a symbol from it if it doesn't already exist,
 * or returning the existing symbol if it does.
 *
 * mrb: The mruby state.
 * name: The string to intern.
 * len: The length of the string.
 *
 * Returns the interned symbol.
 */
MRB_API mrb_sym
mrb_intern(mrb_state *mrb, const char *name, size_t len)
{
  return sym_intern(mrb, name, len, FALSE);
}

/*
 * Interns a static string, creating a symbol from it.
 * This function is similar to mrb_intern, but it assumes that the given
 * string is static and will not be freed.
 *
 * mrb: The mruby state.
 * name: The static string to intern.
 * len: The length of the string.
 *
 * Returns the interned symbol.
 */
MRB_API mrb_sym
mrb_intern_static(mrb_state *mrb, const char *name, size_t len)
{
  return sym_intern(mrb, name, len, TRUE);
}

/*
 * Interns a C string (null-terminated), creating a symbol from it.
 * This function is a convenience wrapper around mrb_intern that
 * automatically calculates the length of the string.
 *
 * mrb: The mruby state.
 * name: The C string to intern.
 *
 * Returns the interned symbol.
 */
MRB_API mrb_sym
mrb_intern_cstr(mrb_state *mrb, const char *name)
{
  return mrb_intern(mrb, name, strlen(name));
}

/*
 * Interns an mruby string value, creating a symbol from it.
 *
 * mrb: The mruby state.
 * str: The mruby string value to intern.
 *
 * Returns the interned symbol.
 */
MRB_API mrb_sym
mrb_intern_str(mrb_state *mrb, mrb_value str)
{
  return mrb_intern(mrb, RSTRING_PTR(str), RSTRING_LEN(str));
}

/*
 * Checks if a symbol already exists for the given string.
 *
 * mrb: The mruby state.
 * name: The string to check.
 * len: The length of the string.
 *
 * Returns the symbol if it exists, otherwise 0.
 */
MRB_API mrb_sym
mrb_intern_check(mrb_state *mrb, const char *name, size_t len)
{
  mrb_sym sym;

  sym_validate_len(mrb, len);
  sym = find_symbol(mrb, name, len, NULL);
  if (sym > 0) return sym;
  return 0;
}

/*
 * Checks if a symbol already exists for the given string.
 *
 * mrb: The mruby state.
 * name: The string to check.
 * len: The length of the string.
 *
 * Returns the symbol as an mrb_value if it exists, otherwise a nil value.
 */
MRB_API mrb_value
mrb_check_intern(mrb_state *mrb, const char *name, size_t len)
{
  mrb_sym sym = mrb_intern_check(mrb, name, len);
  if (sym == 0) return mrb_nil_value();
  return mrb_symbol_value(sym);
}

/*
 * Checks if a symbol already exists for the given C string (null-terminated).
 * This function is a convenience wrapper around mrb_intern_check that
 * automatically calculates the length of the string.
 *
 * mrb: The mruby state.
 * name: The C string to check.
 *
 * Returns the symbol if it exists, otherwise 0.
 */
MRB_API mrb_sym
mrb_intern_check_cstr(mrb_state *mrb, const char *name)
{
  return mrb_intern_check(mrb, name, strlen(name));
}

/*
 * Checks if a symbol already exists for the given C string (null-terminated).
 * This function is similar to mrb_intern_check_cstr, but returns the result
 * as an mrb_value (either the symbol or nil).
 *
 * mrb: The mruby state.
 * name: The C string to check.
 *
 * Returns the symbol as an mrb_value if it exists, otherwise a nil value.
 */
MRB_API mrb_value
mrb_check_intern_cstr(mrb_state *mrb, const char *name)
{
  mrb_sym sym = mrb_intern_check_cstr(mrb, name);
  if (sym == 0) return mrb_nil_value();
  return mrb_symbol_value(sym);
}

/*
 * Checks if a symbol already exists for the given mruby string value.
 *
 * mrb: The mruby state.
 * str: The mruby string value to check.
 *
 * Returns the symbol if it exists, otherwise 0.
 */
MRB_API mrb_sym
mrb_intern_check_str(mrb_state *mrb, mrb_value str)
{
  return mrb_intern_check(mrb, RSTRING_PTR(str), RSTRING_LEN(str));
}

/*
 * Checks if a symbol already exists for the given mruby string value.
 * This function is similar to mrb_intern_check_str, but returns the result
 * as an mrb_value (either the symbol or nil).
 *
 * mrb: The mruby state.
 * str: The mruby string value to check.
 *
 * Returns the symbol as an mrb_value if it exists, otherwise a nil value.
 */
MRB_API mrb_value
mrb_check_intern_str(mrb_state *mrb, mrb_value str)
{
  mrb_sym sym = mrb_intern_check_str(mrb, str);
  if (sym == 0) return mrb_nil_value();
  return mrb_symbol_value(sym);
}

static const char*
sym2name_len(mrb_state *mrb, mrb_sym sym, char *buf, char *tmp, mrb_int *lenp)
{
  if (sym == 0) goto outofsym;
  if (SYMBOL_INLINE_P(sym)) return sym_inline_unpack(sym, buf, lenp);

  {
    const char *name = presym_sym2name(mrb, sym, tmp, lenp);
    if (name) return name;
  }
  sym -= MRB_PRESYM_MAX;

#ifdef MRB_NO_RUNTIME_SYMBOLS
  (void)sym;
  outofsym:
    if (lenp) *lenp = 0;
    return NULL;
#else
  if (mrb->symidx < sym) {
  outofsym:
    if (lenp) *lenp = 0;
    return NULL;
  }

  const char *tagged_ptr = mrb->symtbl[sym];
  const char *symname = symtbl_get_ptr(tagged_ptr);  /* Untag for access */

  if (!symtbl_is_literal(tagged_ptr)) {
    const uint8_t *p = (const uint8_t*)symname;
    uint32_t len = mrb_packed_int_decode(p, &p);
    symname = (const char*)p;
    if (lenp) *lenp = (mrb_int)len;
  }
  else if (lenp) {
    *lenp = (mrb_int)strlen(symname);
  }
  return symname;
#endif
}

/*
 * Retrieves the name and length of a symbol.
 *
 * mrb: The mruby state.
 * sym: The symbol to retrieve the name and length for.
 * lenp: A pointer to an mrb_int where the length of the symbol name will be stored.
 *       This can be NULL if the length is not needed.
 *
 * Returns a pointer to the C string representing the symbol's name,
 * or NULL if the symbol is invalid.
 * For inline symbols, the name is copied to an internal buffer (mrb->symbuf)
 * unless MRB_USE_ALL_SYMBOLS is defined.
 */
MRB_API const char*
mrb_sym_name_len(mrb_state *mrb, mrb_sym sym, mrb_int *lenp)
{
#ifdef MRB_USE_ALL_SYMBOLS
  return sym2name_len(mrb, sym, NULL, NULL, lenp);
#else
  return sym2name_len(mrb, sym, mrb->symbuf, NULL, lenp);
#endif
}

/*
 * Like mrb_sym_name_len, but the name may be written to buf (MRB_SYM_TMP_LEN
 * bytes), so it is valid only while buf is: for a caller that copies or
 * inspects the name and keeps nothing.  Under PRESYM_COMPACT it saves caching
 * a decoded presym name for the rest of the run.
 */
MRB_API const char*
mrb_sym_name_tmp(mrb_state *mrb, mrb_sym sym, char *buf, mrb_int *lenp)
{
  return sym2name_len(mrb, sym, buf, buf, lenp);
}

void
mrb_free_symtbl(mrb_state *mrb)
{
  /* Free symbol string pool chunks */
  struct sym_pool_chunk *chunk = (struct sym_pool_chunk*)mrb->sym_pool;
  while (chunk) {
    struct sym_pool_chunk *next = chunk->next;
    mrb_free(mrb, chunk);
    chunk = next;
  }
  mrb->sym_pool = NULL;
  mrb_free(mrb, mrb->presym_names);
  mrb->presym_names = NULL;

#ifndef MRB_NO_RUNTIME_SYMBOLS
  mrb_free(mrb, (void*)mrb->symtbl);

  /* Free hash table if allocated */
  if (mrb->symhash) {
    mrb_free(mrb, mrb->symhash->symlink);
    mrb_free(mrb, mrb->symhash->buckets);
    mrb_free(mrb, mrb->symhash);
    mrb->symhash = NULL;
  }
#endif
}

void
mrb_init_symtbl(mrb_state *mrb)
{
  /* Initialize in linear mode - hash table allocated on demand */
  mrb->symhash = NULL;
  mrb->sym_pool = NULL;
  mrb->presym_names = NULL;
}

/**********************************************************************
 * Document-class: Symbol
 *
 *  `Symbol` objects represent names and some strings
 *  inside the Ruby
 *  interpreter. They are generated using the `:name` and
 *  `:"string"` literals
 *  syntax, and by the various `to_sym` methods. The same
 *  `Symbol` object will be created for a given name or string
 *  for the duration of a program's execution, regardless of the context
 *  or meaning of that name. Thus if `Fred` is a constant in
 *  one context, a method in another, and a class in a third, the
 *  `Symbol` `:Fred` will be the same object in
 *  all three contexts.
 *
 *     module One
 *       class Fred
 *       end
 *       $f1 = :Fred
 *     end
 *     module Two
 *       Fred = 1
 *       $f2 = :Fred
 *     end
 *     def Fred()
 *     end
 *     $f3 = :Fred
 *     $f1.object_id   #=> 2514190
 *     $f2.object_id   #=> 2514190
 *     $f3.object_id   #=> 2514190
 *
 */

/* 15.2.11.3.2  */
/* 15.2.11.3.3  */
/*
 *  call-seq:
 *     sym.to_s      -> string
 *
 *  Returns the name or string corresponding to *sym*.
 *
 *     :fred.to_s   #=> "fred"
 */
static mrb_value
sym_to_s(mrb_state *mrb, mrb_value sym)
{
  return mrb_sym_str(mrb, mrb_symbol(sym));
}

/*
 *  call-seq:
 *     sym.name   -> string
 *
 *  Returns the name or string corresponding to *sym*. Unlike #to_s, the
 *  returned string is frozen.
 *
 *     :fred.name         #=> "fred"
 *     :fred.name.frozen? #=> true
 */
static mrb_value
sym_name(mrb_state *mrb, mrb_value vsym)
{
  mrb_sym sym = mrb_symbol(vsym);
  mrb_int len;
  const char *name = mrb_sym_name_len(mrb, sym, &len);

  mrb_assert(name != NULL);
  if (SYMBOL_INLINE_P(sym)) {
    return mrb_str_new_frozen(mrb, name, len);
  }
  return mrb_str_new_static_frozen(mrb, name, len);
}

/* 15.2.11.3.4  */
/*
 * Document-method: Symbol#to_sym
 *
 * call-seq:
 *   sym.to_sym   -> sym
 *   sym.intern   -> sym
 *
 * In general, `to_sym` returns the `Symbol` corresponding
 * to an object. As *sym* is already a symbol, `self` is returned
 * in this case.
 */

/* 15.2.11.3.5(x)  */
/*
 *  call-seq:
 *     sym.inspect    -> string
 *
 *  Returns the representation of *sym* as a symbol literal.
 *
 *     :fred.inspect   #=> ":fred"
 */

#if __STDC__
# define SIGN_EXTEND_CHAR(c) ((signed char)(c))
#else  /* not __STDC__ */
/* As in Harbison and Steele.  */
# define SIGN_EXTEND_CHAR(c) ((((unsigned char)(c)) ^ 128) - 128)
#endif
#define is_identchar(c) (SIGN_EXTEND_CHAR(c)!=-1&&(ISALNUM(c) || (c) == '_'))

static mrb_bool
is_special_global_name(const char* m)
{
  switch (*m) {
    case '~': case '*': case '$': case '?': case '!': case '@':
    case '/': case '\\': case ';': case ',': case '.': case '=':
    case ':': case '<': case '>': case '\"':
    case '&': case '`': case '\'': case '+':
    case '0':
      m++;
      break;
    case '-':
      m++;
      if (is_identchar(*m)) m += 1;
      break;
    default:
      if (!ISDIGIT(*m)) return FALSE;
      do m++; while (ISDIGIT(*m));
      break;
  }
  return !*m;
}

static mrb_bool
symname_p(const char *name)
{
  const char *m = name;
  mrb_bool localid = FALSE;

  if (!m) return FALSE;
  switch (*m) {
    case '\0':
      return FALSE;

    case '$':
      if (is_special_global_name(++m)) return TRUE;
      goto id;

    case '@':
      if (*++m == '@') ++m;
      goto id;

    case '<':
      switch (*++m) {
        case '<': ++m; break;
        case '=': if (*++m == '>') m++; break;
        default: break;
      }
      break;

    case '>':
      switch (*++m) {
        case '>': case '=': ++m; break;
        default: break;
      }
      break;

    case '=':
      switch (*++m) {
        case '~': m++; break;
        case '=': if (*++m == '=') m++; break;
        default: return FALSE;
      }
      break;

    case '*':
      if (*++m == '*') m++;
      break;
    case '!':
      switch (*++m) {
        case '=': case '~': m++;
      }
      break;
    case '+': case '-':
      if (*++m == '@') m++;
      break;
    case '|':
      if (*++m == '|') m++;
      break;
    case '&':
      if (*++m == '&') m++;
      break;

    case '^': case '/': case '%': case '~': case '`':
      m++;
      break;

    case '[':
      if (*++m != ']') return FALSE;
      if (*++m == '=') m++;
      break;

    default:
      localid = !ISUPPER(*m);
id:
      if (*m != '_' && !ISALPHA(*m)) return FALSE;
      while (is_identchar(*m)) m += 1;
      if (localid) {
        switch (*m) {
          case '!': case '?': case '=': m++;
          default: break;
        }
      }
      break;
  }
  return *m ? FALSE : TRUE;
}

static mrb_value
sym_inspect(mrb_state *mrb, mrb_value sym)
{
  mrb_sym id = mrb_symbol(sym);
  mrb_int len;
  const char *name = mrb_sym_name_len(mrb, id, &len);
  mrb_value str = mrb_str_new(mrb, NULL, len+1);
  char *sp = RSTRING_PTR(str);

  sp[0] = ':';
  memcpy(sp+1, name, len);
  mrb_assert_int_fit(mrb_int, len, size_t, SIZE_MAX);
  if (!symname_p(name) || strlen(name) != (size_t)len) {
    str = mrb_str_inspect(mrb, str);
    sp = RSTRING_PTR(str);
    sp[0] = ':';
    sp[1] = '"';
  }
#ifdef MRB_UTF8_STRING
  if (SYMBOL_INLINE_P(id)) RSTR_SET_ASCII_FLAG(mrb_str_ptr(str));
#endif
  return str;
}

/*
 * Converts a symbol to an mruby string value.
 *
 * mrb: The mruby state.
 * sym: The symbol to convert.
 *
 * Returns the mruby string value corresponding to the symbol.
 * If the symbol is an inline symbol, a new string is created.
 * Otherwise, a static string (sharing the symbol's name buffer) is returned.
 * Returns an undefined value if the symbol is invalid (though this should not happen).
 */
MRB_API mrb_value
mrb_sym_str(mrb_state *mrb, mrb_sym sym)
{
  mrb_int len;
  const char *name = mrb_sym_name_len(mrb, sym, &len);

  if (!name) return mrb_undef_value(); /* can't happen */
  if (SYMBOL_INLINE_P(sym)) {
    mrb_value str = mrb_str_new(mrb, name, len);
    RSTR_SET_ASCII_FLAG(mrb_str_ptr(str));
    return str;
  }
  return mrb_str_new_static(mrb, name, len);
}

static const char*
sym_cstr(mrb_state *mrb, mrb_sym sym, mrb_bool dump)
{
  mrb_int len;
  const char *name = mrb_sym_name_len(mrb, sym, &len);

  if (!name) return NULL;
  if (strlen(name) == (size_t)len && (!dump || symname_p(name))) {
    return name;
  }
  else {
    mrb_value str = mrb_str_new_static(mrb, name, len);
    str = mrb_str_dump(mrb, str);
    return RSTRING_PTR(str);
  }
}

/*
 * Retrieves the C string representation of a symbol's name.
 *
 * mrb: The mruby state.
 * sym: The symbol to retrieve the name for.
 *
 * Returns a pointer to the C string representing the symbol's name.
 * Returns NULL if the symbol is invalid.
 * If the symbol's name contains null bytes or is not a valid identifier
 * for direct use (based on internal checks in sym_cstr), this function
 * might return a "dumped" (quoted and escaped) version of the name.
 */
MRB_API const char*
mrb_sym_name(mrb_state *mrb, mrb_sym sym)
{
  return sym_cstr(mrb, sym, FALSE);
}

/*
 * Retrieves the C string representation of a symbol's name, suitable for dumping.
 * This version is intended for producing a string that can be safely outputted,
 * for example, in debugging or serialization contexts. It may quote or escape
 * the symbol name if it's not a simple identifier.
 *
 * mrb: The mruby state.
 * sym: The symbol to retrieve the dump name for.
 *
 * Returns a pointer to the C string representing the symbol's name for dumping.
 * Returns NULL if the symbol is invalid.
 */
MRB_API const char*
mrb_sym_dump(mrb_state *mrb, mrb_sym sym)
{
  return sym_cstr(mrb, sym, TRUE);
}

#define lesser(a,b) (((a)>(b))?(b):(a))

static mrb_value
sym_cmp(mrb_state *mrb, mrb_value s1)
{
  mrb_value s2 = mrb_get_arg1(mrb);
  mrb_sym sym1, sym2;

  if (!mrb_symbol_p(s2)) return mrb_nil_value();
  sym1 = mrb_symbol(s1);
  sym2 = mrb_symbol(s2);
  if (sym1 == sym2) return mrb_fixnum_value(0);
  else {
    const char *p1, *p2;
    int retval;
    mrb_int len, len1, len2;
    char buf1[MRB_SYM_TMP_LEN], buf2[MRB_SYM_TMP_LEN];

    p1 = sym2name_len(mrb, sym1, buf1, buf1, &len1);
    p2 = sym2name_len(mrb, sym2, buf2, buf2, &len2);
    len = lesser(len1, len2);
    retval = memcmp(p1, p2, len);
    if (retval == 0) {
      if (len1 == len2) return mrb_fixnum_value(0);
      if (len1 > len2)  return mrb_fixnum_value(1);
      return mrb_fixnum_value(-1);
    }
    if (retval > 0) return mrb_fixnum_value(1);
    return mrb_fixnum_value(-1);
  }
}
#undef lesser

/*
 * Symbol#to_proc: a native lambda (no VM entry, callable from compiled code and
 * natives alike) that sends the symbol to its first argument.
 * Like the former `obj.__send__(mid, *args, &block)` lambda, private methods are
 * callable and method_missing applies.
 */
static mrb_value
sym_proc_call(mrb_state *mrb, mrb_value self)
{
  mrb_sym mid = mrb_symbol(mrb_proc_cfunc_env_get(mrb, 0));
  mrb_callinfo *ci = mrb->c->ci;
  mrb_value kdict = mrb_nil_value();
  const mrb_value *argv;
  mrb_int argc;
  mrb_value blk;

  /* keywords are taken from the frame so that they are forwarded as keywords, not packed into a positional Hash */
  if (ci->nk > 0) kdict = ci->stack[mrb_ci_bidx(ci)-1];
  argc = ci->n;
  if (argc == 15) {
    mrb_value ary = ci->stack[1];
    argc = RARRAY_LEN(ary);
    argv = RARRAY_PTR(ary);
  }
  else {
    argv = ci->stack+1;
  }
  blk = ci->stack[mrb_ci_bidx(ci)];
  if (argc < 1) {
    mrb_argnum_error(mrb, 0, 1, -1);
  }
  return mrb_funcall_send(mrb, argv[0], mid, argc-1, argv+1, kdict, blk);
}

static mrb_value
sym_to_proc(mrb_state *mrb, mrb_value self)
{
  struct RProc *p = mrb_proc_new_cfunc_with_env(mrb, sym_proc_call, 1, &self);
  p->flags |= MRB_PROC_STRICT;  /* lambda? */
  return mrb_obj_value(p);
}

/* ---------------------------*/
#define MRB_MT_CLASS Symbol
static const mrb_mt_entry symbol_rom_entries[] = {
  MRB_MT_ENTRY(sym_to_proc,      MRB_SYM(to_proc), MRB_ARGS_NONE())
  MRB_MT_ENTRY(sym_to_s,         MRB_SYM(to_s), MRB_ARGS_NONE())   /* 15.2.11.3.3 */
  MRB_MT_ENTRY(sym_name,         MRB_SYM(name), MRB_ARGS_NONE())
  MRB_MT_ENTRY(mrb_obj_itself,   MRB_SYM(to_sym), MRB_ARGS_NONE())   /* 15.2.11.3.4 */
  MRB_MT_ENTRY(sym_inspect,      MRB_SYM(inspect), MRB_ARGS_NONE())   /* 15.2.11.3.5(x) */
  MRB_MT_ENTRY(sym_cmp,          MRB_OPSYM(cmp), MRB_ARGS_REQ(1))
  MRB_MT_ENTRY(mrb_obj_equal_m,  MRB_OPSYM(eq), MRB_ARGS_REQ(1))
};
#undef MRB_MT_CLASS

void
mrb_init_symbol(mrb_state *mrb)
{
  struct RClass *sym;

  mrb->symbol_class = sym = mrb_define_class_id(mrb, MRB_SYM(Symbol), mrb->object_class);  /* 15.2.11 */
  MRB_SET_INSTANCE_TT(sym, MRB_TT_SYMBOL);
  mrb_undef_class_method_id(mrb,  sym, MRB_SYM(new));

  MRB_MT_INIT_ROM(mrb, sym, symbol_rom_entries);
}
