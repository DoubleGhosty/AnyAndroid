// search.h (hash tables, binary trees, linear searches, linked lists) as bionic links it
// (android-17.0.0_r1): musl's hsearch.c, lsearch.c and insque.c, OpenBSD's tsearch.c and tfind.c,
// bionic's tdestroy.cpp. Same algorithms: what a program sees of them (a tree walk's order and
// depth, the slot an entry keeps) is Android's.

#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

using Compare = int(AA_SYSV*)(const void*, const void*);

// --- hsearch --------------------------------------------------------------------------------------

struct Entry {  // ENTRY
  char* key;
  void* data;
};
enum Action : int { kFind = 0, kEnter = 1 };
// An open-addressing table of 2^n entries, probed quadratically.
struct HashTable {
  Entry* entries;
  size_t mask;
  size_t used;
};
struct HashData {  // struct hsearch_data
  HashTable* table;
  unsigned unused[2];
};
HashData g_table{};  // hcreate's

size_t key_hash(const char* k) {
  size_t h = 0;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(k); *p; ++p) h = 31 * h + *p;
  return h;
}

// The slot of `key`: its entry's, or the free one it would take.
Entry* slot(const HashTable& t, const char* key, size_t hash) {
  for (size_t i = hash, j = 1;; i += j++) {
    Entry* e = t.entries + (i & t.mask);
    if (!e->key || std::strcmp(e->key, key) == 0) return e;
  }
}

bool resize(HashTable& t, size_t count) {
  constexpr size_t kLeast = 8, kMost = SIZE_MAX / 2 + 1;
  if (count > kMost) count = kMost;
  size_t size = kLeast;
  while (size < count) size *= 2;
  Entry* before = t.entries;
  const size_t old_size = t.mask + 1;
  auto* entries = static_cast<Entry*>(std::calloc(size, sizeof(Entry)));
  if (!entries) return set_errno(kENOMEM), false;
  t.entries = entries;
  t.mask = size - 1;
  if (!before) return true;
  for (Entry* e = before; e < before + old_size; ++e) {
    if (e->key) *slot(t, e->key, key_hash(e->key)) = *e;
  }
  std::free(before);
  return true;
}

int AA_SYSV bi_hcreate_r(size_t count, HashData* d) {
  d->table = static_cast<HashTable*>(std::calloc(1, sizeof(HashTable)));
  if (!d->table) return set_errno(kENOMEM), 0;
  if (resize(*d->table, count)) return 1;
  std::free(d->table);
  d->table = nullptr;
  return 0;
}
void AA_SYSV bi_hdestroy_r(HashData* d) {
  if (d->table) std::free(d->table->entries);
  std::free(d->table);
  d->table = nullptr;
}
int AA_SYSV bi_hsearch_r(Entry item, int action, Entry** result, HashData* d) {
  *result = nullptr;
  if (!d->table) return 0;  // no hcreate: musl reads through the null pointer
  HashTable& t = *d->table;
  const size_t hash = key_hash(item.key);
  Entry* e = slot(t, item.key, hash);
  if (!e->key) {
    if (action == kFind) return 0;
    *e = item;
    if (++t.used > t.mask - t.mask / 4) {
      if (!resize(t, 2 * t.used)) {
        --t.used;
        e->key = nullptr;
        return 0;
      }
      e = slot(t, item.key, hash);
    }
  }
  *result = e;
  return 1;
}
int AA_SYSV bi_hcreate(size_t count) { return bi_hcreate_r(count, &g_table); }
void AA_SYSV bi_hdestroy() { bi_hdestroy_r(&g_table); }
Entry* AA_SYSV bi_hsearch(Entry item, int action) {
  Entry* e;
  bi_hsearch_r(item, action, &e, &g_table);
  return e;
}

// --- tsearch --------------------------------------------------------------------------------------

struct Node {  // the key first: callers read *(T**)node
  void* key;
  Node* left;
  Node* right;
};
enum Visit : int { kPreorder, kPostorder, kEndorder, kLeaf };

void* AA_SYSV bi_tfind(const void* key, void* const* root, Compare cmp) {
  if (!root) return nullptr;
  for (Node* n = static_cast<Node*>(*root); n;) {
    const int r = cmp(key, n->key);
    if (r == 0) return n;
    n = r < 0 ? n->left : n->right;
  }
  return nullptr;
}
void* AA_SYSV bi_tsearch(const void* key, void** root, Compare cmp) {
  if (!root) return nullptr;
  Node** at = reinterpret_cast<Node**>(root);
  while (*at) {
    const int r = cmp(key, (*at)->key);
    if (r == 0) return *at;
    at = r < 0 ? &(*at)->left : &(*at)->right;
  }
  auto* n = static_cast<Node*>(allocate(sizeof(Node)));
  if (!n) return nullptr;
  *n = {const_cast<void*>(key), nullptr, nullptr};
  *at = n;
  return n;
}
// The parent of the node removed (a non-null value for the root's), null when there is none.
void* AA_SYSV bi_tdelete(const void* key, void** root, Compare cmp) {
  Node** at = reinterpret_cast<Node**>(root);
  if (!at || !*at) return nullptr;
  void* parent = reinterpret_cast<void*>(uintptr_t(1));
  for (int r; (r = cmp(key, (*at)->key)) != 0;) {
    parent = *at;
    at = r < 0 ? &(*at)->left : &(*at)->right;
    if (!*at) return nullptr;
  }
  Node* gone = *at;
  Node* heir = gone->left;
  Node* right = gone->right;
  if (!heir) {
    heir = right;
  } else if (right) {
    if (!right->left) {
      right->left = heir;
      heir = right;
    } else {  // the leftmost node of the right branch takes its place
      Node* above = right;
      for (heir = right->left; heir->left; heir = above->left) above = heir;
      above->left = heir->right;
      heir->left = gone->left;
      heir->right = gone->right;
    }
  }
  *at = heir;
  std::free(gone);
  return parent;
}

using Visitor = void(AA_SYSV*)(const void*, int, int);
void walk(const Node* n, Visitor visit, int level) {
  if (!n->left && !n->right) return visit(n, kLeaf, level);
  visit(n, kPreorder, level);
  if (n->left) walk(n->left, visit, level + 1);
  visit(n, kPostorder, level);
  if (n->right) walk(n->right, visit, level + 1);
  visit(n, kEndorder, level);
}
void AA_SYSV bi_twalk(const void* root, Visitor visit) {
  if (root && visit) walk(static_cast<const Node*>(root), visit, 0);
}
void AA_SYSV bi_tdestroy(void* root, void(AA_SYSV* destroy)(void*)) {
  auto* n = static_cast<Node*>(root);
  if (!n) return;
  bi_tdestroy(n->left, destroy);
  bi_tdestroy(n->right, destroy);
  destroy(n->key);
  std::free(n);
}

// --- lsearch, insque -----------------------------------------------------------------------------

void* AA_SYSV bi_lfind(const void* key, const void* base, size_t* count, size_t width, Compare cmp) {
  char* p = static_cast<char*>(const_cast<void*>(base));
  for (size_t n = *count; n; --n, p += width) {
    if (cmp(key, p) == 0) return p;
  }
  return nullptr;
}
void* AA_SYSV bi_lsearch(const void* key, void* base, size_t* count, size_t width, Compare cmp) {
  if (void* found = bi_lfind(key, base, count, width, cmp)) return found;
  return std::memcpy(static_cast<char*>(base) + (*count)++ * width, key, width);
}

struct Link {
  Link *next, *previous;
};
void AA_SYSV bi_insque(void* element, void* after) {
  auto* e = static_cast<Link*>(element);
  auto* p = static_cast<Link*>(after);
  if (!p) {
    *e = {nullptr, nullptr};
    return;
  }
  *e = {p->next, p};
  p->next = e;
  if (e->next) e->next->previous = e;
}
void AA_SYSV bi_remque(void* element) {
  auto* e = static_cast<Link*>(element);
  if (e->next) e->next->previous = e->previous;
  if (e->previous) e->previous->next = e->next;
}

}  // namespace

void add_search(Table& t) {
  t["hcreate"] = addr(&bi_hcreate);
  t["hcreate_r"] = addr(&bi_hcreate_r);
  t["hdestroy"] = addr(&bi_hdestroy);
  t["hdestroy_r"] = addr(&bi_hdestroy_r);
  t["hsearch"] = addr(&bi_hsearch);
  t["hsearch_r"] = addr(&bi_hsearch_r);
  t["tsearch"] = addr(&bi_tsearch);
  t["tfind"] = addr(&bi_tfind);
  t["tdelete"] = addr(&bi_tdelete);
  t["twalk"] = addr(&bi_twalk);
  t["tdestroy"] = addr(&bi_tdestroy);
  t["lfind"] = addr(&bi_lfind);
  t["lsearch"] = addr(&bi_lsearch);
  t["insque"] = addr(&bi_insque);
  t["remque"] = addr(&bi_remque);
}

}  // namespace aa::bionic
