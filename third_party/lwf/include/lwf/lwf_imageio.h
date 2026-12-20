/*
 * lwf_imageio.h -- the LightWave side of image and animation loaders and
 * savers, so a plugin holds only its file format:
 *
 *   loading a picture     lwf_image_send     pixels -> LightWave
 *   loading a frame       lwf_frame_send     the same, for an AnimLoader
 *   saving a picture      lwf_image_receive  LightWave -> pixels
 *   saving an animation   LWFFrameGather     scanlines -> whole frames
 *   telling the user      lwf_report_load_error, lwf_report_save_error
 *   asking the scene      lwf_video_fps, lwf_output_is_linear
 *
 * Codecs, preferences and recognising a file stay in the plugin.
 *
 * Nothing here needs lwf_init: loaders and savers also run in lwsn, which
 * has no XPanel global, so the calls that need the host take the GlobalFunc.
 *
 * An image loader:
 *
 *     FILE *f = lwf_fopen(local->filename, "rb");
 *     if (!f)        { local->result = IPSTAT_BADFILE; return AFUNC_OK; }
 *     if (!is_mine(f)) { fclose(f); local->result = IPSTAT_NOREC; return AFUNC_OK; }
 *     if (!decode(f, &w, &h, &rgba, why)) {
 *         lwf_report_load_error(global, "My Format", local->filename, why);
 *         local->result = IPSTAT_BADFILE;
 *     } else {
 *         LWFImage img = { .width = w, .height = h, .channels = 4, .pixels = rgba };
 *         lwf_image_send(local, &img);             (sets local->result)
 *     }
 *
 * An image saver:
 *
 *     LWFImage img;
 *     if (lwf_image_receive(local, 4, 1, &img) == IPSTAT_OK) {
 *         if (!encode(&img, local->filename, why)) {
 *             lwf_report_save_error(global, "My Format", local->filename, why);
 *             local->result = IPSTAT_FAILED;
 *         }
 *         lwf_image_free(&img);
 *     }
 *
 * The rules these follow, so a plugin need not know them:
 *   - LightWave silently drops an image whose protocol never got done().
 *   - IPSTAT_NOREC means "not my format, try another loader". It is only for
 *     a file the plugin did not recognise: say nothing, and never return it
 *     for a file that is yours but broken.
 *   - LWIMPAR_GAMMA sent by a loader made LightWave reject the image. The
 *     senders here do not send it; LightWave's colour space settings for
 *     8-bit and float files decide.
 *   - An AnimSaver's write() gets ONE SCANLINE per call, not a frame.
 */
#ifndef LWF_IMAGEIO_H
#define LWF_IMAGEIO_H

#include <stddef.h>
#include <lwserver.h>
#include <lwimageio.h>
#include <lwanimlod.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A picture in memory, interleaved. Zeroed fields are the usual case: 8-bit,
   rows tightly packed and top row first, square pixels. */
typedef struct LWFImage {
    int    width, height;
    int    channels;        /* 1 grey, 3 RGB, 4 RGBA                         */
    int    is_float;        /* 0: unsigned char, 1: float                    */
    void  *pixels;
    size_t row_bytes;       /* from one row to the next; 0 = tightly packed  */
    int    bottom_up;       /* the first row in memory is the bottom one     */
    int    drop_alpha;      /* RGBA in memory, sent as RGB (opaque pictures) */
    double pixel_aspect;    /* 0 or 1: square, not sent                      */
} LWFImage;

/* ---- loading ------------------------------------------------------------ */

/* Send the picture to LightWave and set local->result, which is also
   returned: IPSTAT_OK, _ABORT (LightWave stopped it) or _FAILED. Never
   _NOREC. The pixels stay the caller's. */
int lwf_image_send(LWImageLoaderLocal *local, const LWFImage *img);

/* The same from an AnimLoader's evaluate(). */
int lwf_frame_send(LWAnimFrameAccess *access, const LWFImage *img);

/* ---- saving ------------------------------------------------------------- */

/* Take the picture from LightWave as `channels` (1, 3 or 4) of 8-bit or float;
   LightWave converts. Sets local->result and returns it. On IPSTAT_OK `out`
   holds a packed picture, top row first, with the pixel aspect LightWave gave
   (1 if none): free it with lwf_image_free. Otherwise `out` is empty. */
int  lwf_image_receive(LWImageSaverLocal *local, int channels, int is_float, LWFImage *out);
void lwf_image_free(LWFImage *img);

/* ---- animation savers --------------------------------------------------- */

/* Puts the scanlines an AnimSaver's write() gets back together as frames:
 *
 *     open    if (!lwf_gather_open(&s->g, w, h, 1)) return "Out of memory";
 *     begin   lwf_gather_begin(&s->g);
 *     write   if (lwf_gather_row(&s->g, R, G, B, A)) encode(s, s->g.plane);
 *     close   lwf_gather_close(&s->g);
 *
 * Planes are packed, top row first, in the type the handler asked for
 * (is_float 1 = LWAST_FLOAT, 0 = LWAST_UBYTE). */
typedef struct LWFFrameGather {
    int    width, height, is_float;
    void  *plane[4];        /* R, G, B, A                                    */
    int    has_alpha;       /* the frame came with alpha; if not, A is opaque */
    int    rows;            /* rows of the current frame so far              */
    size_t row_bytes;
} LWFFrameGather;

int  lwf_gather_open(LWFFrameGather *g, int w, int h, int is_float);   /* 1, or 0: no memory or a bad size */
/* A new frame: an unfinished one (a stopped render) is dropped. */
void lwf_gather_begin(LWFFrameGather *g);
/* One scanline. Returns 1 when it completes the frame: use the planes before
   the next call, which starts the next frame even without a begin. */
int  lwf_gather_row(LWFFrameGather *g, const void *r, const void *gr, const void *b, const void *a);
void lwf_gather_close(LWFFrameGather *g);              /* safe to repeat */

/* ---- the host ----------------------------------------------------------- */

/* "My Format: can't load picture.abc - reason" as a LightWave error. One line,
   because the message area shows only one. Quiet where there are no messages. */
void lwf_report_load_error(GlobalFunc *global, const char *format, const char *path, const char *reason);
void lwf_report_save_error(GlobalFunc *global, const char *format, const char *path, const char *reason);

/* The rate a rendered animation plays at: the scene's frames per second, over
   the frame step when frames are skipped. 30 if the scene has none. */
double lwf_video_fps(GlobalFunc *global);

/* 1 if the Output colour space is Linear, so frames reach a saver unencoded;
   0 if it is anything else or cannot be read. */
int lwf_output_is_linear(GlobalFunc *global);

#ifdef __cplusplus
}
#endif

#endif /* LWF_IMAGEIO_H */
