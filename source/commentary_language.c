#include "commentary_language.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Local converter v182. Pin both CPK directories, both control trees, the
 * entire ACB graph and the sorted plain-header index to the reviewed roster.
 * Do not scan hundreds of MB of streaming data during boot. */
#define AR_ROSTER "5751fb78acb52b65"
#define AR_VOICE "./Commentary/Arabic.cpk"
#define AR_CONTROL "./Commentary/ArabicControl.cpk"
#define AR_BYTES 470147072L
#define AR_PREFIX 5074944L
#define AR_SUFFIX 469960704L
#define AR_CONTROL_BYTES 186368L
#define AR_HEADERS 13624u
#define AR_METADATA UINT64_C(0x66260f355c9a913d)
#define AR_CONFIG UINT64_C(0xd6ec195e2f9a6904)
#define FNV_START UINT64_C(0xcbf29ce484222325)

static uint64_t headers[AR_HEADERS];
static int active;

static uint64_t hash_bytes(uint64_t hash, const unsigned char *data, size_t size) {
  for (size_t i = 0; i < size; ++i)
    hash = (hash ^ data[i]) * UINT64_C(0x100000001b3);
  return hash;
}

static int hash_range(FILE *f, long offset, long bytes, uint64_t *hash) {
  unsigned char block[8192];
  if (fseek(f, offset, SEEK_SET)) return 0;
  while (bytes > 0) {
    size_t n = bytes < (long)sizeof(block) ? (size_t)bytes : sizeof(block);
    if (fread(block, 1, n, f) != n) return 0;
    *hash = hash_bytes(*hash, block, n);
    bytes -= (long)n;
  }
  return 1;
}

int commentary_init(const char *roster, int request_arabic) {
  active = 0;
  if (!roster || strcmp(roster, AR_ROSTER)) return 0;
  FILE *f = fopen(AR_CONTROL, "rb");
  if (!f) return 0;
  uint64_t hash = FNV_START;
  int ok = !fseek(f, 0, SEEK_END) && ftell(f) == AR_CONTROL_BYTES &&
      hash_range(f, 0, AR_CONTROL_BYTES, &hash) && hash == AR_CONFIG;
  fclose(f);
  if (!ok) return 0;
  f = fopen(AR_VOICE, "rb");
  if (!f) return 0;
  hash = FNV_START;
  ok = !fseek(f, 0, SEEK_END) && ftell(f) == AR_BYTES &&
      hash_range(f, 0, AR_PREFIX, &hash) &&
      hash_range(f, AR_SUFFIX, AR_BYTES - AR_SUFFIX, &hash) && hash == AR_METADATA;
  if (ok && request_arabic) {
    /* Fixed little-endian layout on Switch. The dummy member starts at 2048. */
    ok = !fseek(f, 2048 + 16, SEEK_SET) &&
        fread(headers, sizeof(*headers), AR_HEADERS, f) == AR_HEADERS;
    active = ok;
  }
  fclose(f);
  return ok;
}

int commentary_arabic_active(void) { return active; }

const char *commentary_read_path(const char *path) {
  if (!active || !path) return path;
  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  const char *backslash = strrchr(name, '\\');
  if (backslash) name = backslash + 1;
  if (!strcasecmp(name, "dt510_mobile_eng_all.cpk")) return AR_VOICE;
  if (!strcasecmp(name, "dt530_mobile_eng_all.cpk")) return AR_CONTROL;
  return path;
}

/* Identify the actual pre-mount ACB, independently of the selected language.
 * Boot already verifies the full Arabic metadata. This short fingerprint is
 * for diagnostics only, never for authorizing a decoder or a player name. */
const char *commentary_bank_language(const char *name, const void *data, uint32_t size) {
  static const struct {
    const char *name;
    uint32_t arabic_bytes, english_bytes;
    uint64_t arabic_hash, english_hash;
  } banks[] = {
    {"00_TEAM.awb",   1609504, 4394368, UINT64_C(0x0114726454a0abc2), UINT64_C(0x6477b4293207cde5)},
    {"10_PLAYER.awb", 2892224, 6262016, UINT64_C(0x91066857255cbdec), UINT64_C(0x7f50945e37f1fc78)},
    {"20_MAIN.awb",    230208,  207168, UINT64_C(0x07792dd511dfd17a), UINT64_C(0xe4f02b9d0efca708)},
    {"30_MAIN.awb",    126176,   97664, UINT64_C(0x6814f43c61081e27), UINT64_C(0x242050f47f76232e)},
    {"40_MAIN.awb",     15200,   18752, UINT64_C(0xf135d78df8c39a73), UINT64_C(0xa50d7ef7efead401)},
  };
  if (!name) return NULL;
  for (size_t i = 0; i < sizeof(banks) / sizeof(*banks); ++i) {
    if (strcasecmp(name, banks[i].name)) continue;
    if (!data || size < 256) return "unknown";
    uint64_t hash = hash_bytes(FNV_START, data, 256);
    if (size == banks[i].arabic_bytes && hash == banks[i].arabic_hash) return "Arabic";
    if (size == banks[i].english_bytes && hash == banks[i].english_hash) return "English";
    return "unknown";
  }
  return NULL;
}

int commentary_plain_header(const void *first, int64_t n, const void *second, int64_t m) {
  if (!active || n < 0 || m < 0 || (n && !first)) return 0;
  const size_t front = n < 96 ? (size_t)n : 96u;
  if (front < 96 && (!second || m < (int64_t)(96 - front))) return 0;
  uint64_t key = hash_bytes(FNV_START, first, front);
  if (front < 96) key = hash_bytes(key, second, 96 - front);
  size_t lo = 0, hi = AR_HEADERS;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (headers[mid] == key) return 1;
    if (headers[mid] < key) lo = mid + 1;
    else hi = mid;
  }
  return 0;
}
