/* Single-translation-unit Wuffs v0.4 implementation and C bridge for nx.rpg jsc-mvz.
 * Only PNG, JPEG, GIF and their compression/checksum dependencies are compiled.
 * All decoder state and workbuf memory are pre-allocated once per context and reused
 * across decodes (zero per-decode heap allocations inside Wuffs). */
#define WUFFS_IMPLEMENTATION
#define WUFFS_CONFIG__MODULES
#define WUFFS_CONFIG__MODULE__BASE
#define WUFFS_CONFIG__MODULE__ADLER32
#define WUFFS_CONFIG__MODULE__CRC32
#define WUFFS_CONFIG__MODULE__DEFLATE
#define WUFFS_CONFIG__MODULE__ZLIB
#define WUFFS_CONFIG__MODULE__LZW
#define WUFFS_CONFIG__MODULE__PNG
#define WUFFS_CONFIG__MODULE__JPEG
#define WUFFS_CONFIG__MODULE__GIF

#include "wuffs-v0.4.c"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
  NXRPG_WUFFS_FMT_PNG = 1,
  NXRPG_WUFFS_FMT_JPEG = 2,
  NXRPG_WUFFS_FMT_GIF = 3,
};

typedef void* (*nxrpg_pixel_alloc_fn)(void* user_ctx, size_t byte_size);
typedef void (*nxrpg_pixel_free_fn)(void* user_ctx, void* ptr);

typedef struct nxrpg_wuffs_ctx {
  uint8_t* decoder_buf;
  size_t decoder_buf_size;
  uint8_t* workbuf;
  size_t workbuf_size;
} nxrpg_wuffs_ctx;

static size_t max_size3(size_t a, size_t b, size_t c) {
  size_t m = a > b ? a : b;
  return m > c ? m : c;
}

nxrpg_wuffs_ctx* nxrpg_wuffs_create(size_t workbuf_bytes) {
  nxrpg_wuffs_ctx* ctx = (nxrpg_wuffs_ctx*)calloc(1, sizeof(nxrpg_wuffs_ctx));
  if (!ctx) return NULL;

  const size_t dec_size = max_size3(
      sizeof__wuffs_png__decoder(),
      sizeof__wuffs_jpeg__decoder(),
      sizeof__wuffs_gif__decoder());
  const size_t wb_size = workbuf_bytes >= (64u * 1024u) ? workbuf_bytes : (64u * 1024u);

  ctx->decoder_buf = (uint8_t*)calloc(1, dec_size);
  ctx->workbuf = (uint8_t*)malloc(wb_size);
  if (!ctx->decoder_buf || !ctx->workbuf) {
    free(ctx->decoder_buf);
    free(ctx->workbuf);
    free(ctx);
    return NULL;
  }
  ctx->decoder_buf_size = dec_size;
  ctx->workbuf_size = wb_size;
  return ctx;
}

void nxrpg_wuffs_destroy(nxrpg_wuffs_ctx* ctx) {
  if (!ctx) return;
  free(ctx->decoder_buf);
  free(ctx->workbuf);
  free(ctx);
}

size_t nxrpg_wuffs_workbuf_size(const nxrpg_wuffs_ctx* ctx) {
  return ctx ? ctx->workbuf_size : 0;
}

int nxrpg_wuffs_decode_rgba(
    nxrpg_wuffs_ctx* ctx,
    int format,
    const uint8_t* encoded,
    size_t encoded_size,
    uint32_t max_dim,
    nxrpg_pixel_alloc_fn alloc_fn,
    nxrpg_pixel_free_fn free_fn,
    void* user_ctx,
    uint32_t* out_width,
    uint32_t* out_height,
    uint32_t* out_stride,
    void** out_pixels,
    size_t* out_byte_size) {
  if (!ctx || !encoded || encoded_size == 0 || !alloc_fn || !free_fn) return 0;

  wuffs_base__image_decoder* dec = NULL;
  const uint32_t init_opts = WUFFS_INITIALIZE__LEAVE_INTERNAL_BUFFERS_UNINITIALIZED;

  if (format == NXRPG_WUFFS_FMT_PNG) {
    wuffs_png__decoder* d = (wuffs_png__decoder*)ctx->decoder_buf;
    wuffs_base__status st = wuffs_png__decoder__initialize(
        d, sizeof__wuffs_png__decoder(), WUFFS_VERSION, init_opts);
    if (!wuffs_base__status__is_ok(&st)) return 0;
    dec = wuffs_png__decoder__upcast_as__wuffs_base__image_decoder(d);
  } else if (format == NXRPG_WUFFS_FMT_JPEG) {
    wuffs_jpeg__decoder* d = (wuffs_jpeg__decoder*)ctx->decoder_buf;
    wuffs_base__status st = wuffs_jpeg__decoder__initialize(
        d, sizeof__wuffs_jpeg__decoder(), WUFFS_VERSION, init_opts);
    if (!wuffs_base__status__is_ok(&st)) return 0;
    dec = wuffs_jpeg__decoder__upcast_as__wuffs_base__image_decoder(d);
  } else if (format == NXRPG_WUFFS_FMT_GIF) {
    wuffs_gif__decoder* d = (wuffs_gif__decoder*)ctx->decoder_buf;
    wuffs_base__status st = wuffs_gif__decoder__initialize(
        d, sizeof__wuffs_gif__decoder(), WUFFS_VERSION, init_opts);
    if (!wuffs_base__status__is_ok(&st)) return 0;
    dec = wuffs_gif__decoder__upcast_as__wuffs_base__image_decoder(d);
  } else {
    return 0;
  }

  wuffs_base__io_buffer src =
      wuffs_base__ptr_u8__reader((uint8_t*)encoded, encoded_size, true);

  wuffs_base__image_config img_cfg;
  memset(&img_cfg, 0, sizeof(img_cfg));
  wuffs_base__status cfg_st =
      wuffs_base__image_decoder__decode_image_config(dec, &img_cfg, &src);
  if (!wuffs_base__status__is_ok(&cfg_st)) return 0;

  const uint32_t width = wuffs_base__pixel_config__width(&img_cfg.pixcfg);
  const uint32_t height = wuffs_base__pixel_config__height(&img_cfg.pixcfg);
  if (width == 0 || height == 0 || width > max_dim || height > max_dim) return 0;

  const uint64_t stride64 = (uint64_t)width * 4ULL;
  const uint64_t bytes64 = stride64 * (uint64_t)height;
  if (bytes64 > (uint64_t)SIZE_MAX) return 0;

  const wuffs_base__range_ii_u64 wb_range = wuffs_base__image_decoder__workbuf_len(dec);
  if (wb_range.min_incl > (uint64_t)ctx->workbuf_size) {
    /* Allow growing reusable workbuf up to 32 MiB for large interlaced/progressive images */
    if (wb_range.min_incl > (32ULL * 1024ULL * 1024ULL)) return 0;
    const size_t new_size = (size_t)wb_range.min_incl;
    uint8_t* grown = (uint8_t*)realloc(ctx->workbuf, new_size);
    if (!grown) return 0;
    ctx->workbuf = grown;
    ctx->workbuf_size = new_size;
  }

  wuffs_base__pixel_config__set(
      &img_cfg.pixcfg,
      WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL,
      WUFFS_BASE__PIXEL_SUBSAMPLING__NONE,
      width,
      height);

  const size_t byte_size = (size_t)bytes64;
  void* pixels = alloc_fn(user_ctx, byte_size);
  if (!pixels) return 0;

  wuffs_base__pixel_buffer pixbuf;
  memset(&pixbuf, 0, sizeof(pixbuf));
  wuffs_base__status pb_st = wuffs_base__pixel_buffer__set_from_slice(
      &pixbuf,
      &img_cfg.pixcfg,
      wuffs_base__make_slice_u8((uint8_t*)pixels, byte_size));
  if (!wuffs_base__status__is_ok(&pb_st)) {
    free_fn(user_ctx, pixels);
    return 0;
  }

  wuffs_base__frame_config frame_cfg;
  memset(&frame_cfg, 0, sizeof(frame_cfg));
  wuffs_base__status fc_st =
      wuffs_base__image_decoder__decode_frame_config(dec, &frame_cfg, &src);
  if (!wuffs_base__status__is_ok(&fc_st)) {
    free_fn(user_ctx, pixels);
    return 0;
  }

  if (format == NXRPG_WUFFS_FMT_GIF) {
    memset(pixels, 0, byte_size);
  }

  wuffs_base__status df_st = wuffs_base__image_decoder__decode_frame(
      dec,
      &pixbuf,
      &src,
      WUFFS_BASE__PIXEL_BLEND__SRC,
      wuffs_base__make_slice_u8(ctx->workbuf, ctx->workbuf_size),
      NULL);
  if (!wuffs_base__status__is_ok(&df_st)) {
    free_fn(user_ctx, pixels);
    return 0;
  }

  *out_width = width;
  *out_height = height;
  *out_stride = (uint32_t)stride64;
  *out_pixels = pixels;
  *out_byte_size = byte_size;
  return 1;
}
