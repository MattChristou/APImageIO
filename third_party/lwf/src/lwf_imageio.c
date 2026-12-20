/*
 * lwf_imageio.c -- image and animation loaders and savers (lwf_imageio.h).
 */
#include "lwf/lwf_imageio.h"

#include <lwcolorspace.h>
#include <lwhost.h>
#include <lwrender.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The host type of a layout, or -1. */
static int image_type(int channels, int is_float)
{
    switch (channels) {
    case 1:  return is_float ? LWIMTYP_GREYFP : LWIMTYP_GREY8;
    case 3:  return is_float ? LWIMTYP_RGBFP  : LWIMTYP_RGB24;
    case 4:  return is_float ? LWIMTYP_RGBAFP : LWIMTYP_RGBA32;
    default: return -1;
    }
}

static size_t packed_row(int width, int channels, int is_float)
{
    return (size_t)width * (size_t)channels * (is_float ? sizeof(float) : 1);
}

/* A status from the host that is not OK. NOREC would send LightWave on to the
   next loader with a file that is ours. */
static int host_failure(int status)
{
    return status == IPSTAT_NOREC ? IPSTAT_FAILED : status;
}

/* ---- loading ------------------------------------------------------------ */

/* What a send needs, made before begin(), so a failure leaves nothing to
   undo in the host. */
typedef struct {
    int            type;
    size_t         stride;
    unsigned char *row;         /* only when alpha is dropped */
} SendPlan;

static int plan_send(const LWFImage *img, SendPlan *p)
{
    memset(p, 0, sizeof *p);
    if (!img || !img->pixels || img->width <= 0 || img->height <= 0) return 0;
    int drop = img->drop_alpha && img->channels == 4;
    p->type = image_type(drop ? 3 : img->channels, img->is_float);
    if (p->type < 0) return 0;
    size_t packed = packed_row(img->width, img->channels, img->is_float);
    p->stride = img->row_bytes ? img->row_bytes : packed;
    if (p->stride < packed) return 0;
    if (drop) {
        p->row = malloc(packed_row(img->width, 3, img->is_float));
        if (!p->row) return 0;
    }
    return 1;
}

static int send_rows(LWImageProtocolID ip, const LWFImage *img, const SendPlan *p)
{
    int status = IPSTAT_OK;
    LWIP_SETSIZE(ip, img->width, img->height);
    if (img->pixel_aspect > 0.0 && img->pixel_aspect != 1.0 && ip->setParam) {
        char text[64];
        snprintf(text, sizeof text, "%g", img->pixel_aspect);
        LWIP_SETPARAM(ip, LWIMPAR_ASPECT, text);
    }
    size_t sample = img->is_float ? sizeof(float) : 1;
    for (int y = 0; y < img->height; ++y) {
        int from = img->bottom_up ? img->height - 1 - y : y;
        unsigned char *src = (unsigned char *)img->pixels + (size_t)from * p->stride;
        if (p->row) {
            for (int x = 0; x < img->width; ++x)
                memcpy(p->row + (size_t)x * 3 * sample, src + (size_t)x * 4 * sample, 3 * sample);
            src = p->row;
        }
        int r = LWIP_SENDLINE(ip, y, (LWPixelID)src);
        if (r) {
            status = r == IPSTAT_ABORT ? IPSTAT_ABORT : IPSTAT_FAILED;
            break;
        }
    }
    /* Always: without it LightWave drops the image and says nothing. */
    int done = LWIP_DONE(ip, status);
    if (status == IPSTAT_OK && done != IPSTAT_OK) status = host_failure(done);
    return status;
}

int lwf_image_send(LWImageLoaderLocal *local, const LWFImage *img)
{
    SendPlan p;
    int status = IPSTAT_FAILED;
    if (plan_send(img, &p)) {
        LWImageProtocolID ip = local->begin(local->priv_data, (LWImageType)p.type);
        if (ip) {
            status = send_rows(ip, img, &p);
            local->done(local->priv_data, ip);
        }
    }
    free(p.row);
    local->result = status;
    return status;
}

int lwf_frame_send(LWAnimFrameAccess *access, const LWFImage *img)
{
    SendPlan p;
    int status = IPSTAT_FAILED;
    if (plan_send(img, &p)) {
        LWImageProtocolID ip = access->begin(access->priv_data, p.type);
        if (ip) {
            status = send_rows(ip, img, &p);
            access->done(access->priv_data, ip);
        }
    }
    free(p.row);
    return status;
}

/* ---- saving ------------------------------------------------------------- */

typedef struct {
    LWFImage *img;
    int       status;
    int       rows;
} Receiver;

static void recv_size(void *priv, int w, int h)
{
    Receiver *r = priv;
    LWFImage *m = r->img;
    free(m->pixels);
    m->pixels = NULL;
    m->width = w;
    m->height = h;
    m->row_bytes = 0;
    r->rows = 0;
    if (w > 0 && h > 0) {
        m->row_bytes = packed_row(w, m->channels, m->is_float);
        m->pixels = calloc((size_t)h, m->row_bytes);   /* checks the product */
    }
    if (!m->pixels) r->status = IPSTAT_FAILED;
}

static int recv_param(void *priv, LWImageParam param, const char *value)
{
    Receiver *r = priv;
    if (param == LWIMPAR_ASPECT && value) {
        double a = atof(value);
        if (a > 0.0) r->img->pixel_aspect = a;
    }
    return 0;
}

static int recv_line(void *priv, int y, const LWPixelID pixels)
{
    Receiver *r = priv;
    LWFImage *m = r->img;
    if (r->status != IPSTAT_OK) return IPSTAT_FAILED;
    if (!m->pixels || !pixels || y < 0 || y >= m->height) {
        r->status = IPSTAT_FAILED;
        return IPSTAT_FAILED;
    }
    memcpy((unsigned char *)m->pixels + (size_t)y * m->row_bytes, pixels, m->row_bytes);
    r->rows++;
    return IPSTAT_OK;
}

static void recv_map(void *priv, int index, const unsigned char rgb[3])
{
    (void)priv; (void)index; (void)rgb;        /* only indexed types have one */
}

static int recv_done(void *priv, int status)
{
    Receiver *r = priv;
    if (status != IPSTAT_OK && r->status == IPSTAT_OK) r->status = host_failure(status);
    return r->status;
}

int lwf_image_receive(LWImageSaverLocal *local, int channels, int is_float, LWFImage *out)
{
    memset(out, 0, sizeof *out);
    int type = image_type(channels, is_float);
    if (type < 0) return local->result = IPSTAT_FAILED;
    out->channels = channels;
    out->is_float = is_float ? 1 : 0;
    out->pixel_aspect = 1.0;

    Receiver r = { out, IPSTAT_OK, 0 };
    LWImageProtocol ip;
    memset(&ip, 0, sizeof ip);
    ip.type      = type;
    ip.priv_data = &r;
    ip.done      = recv_done;
    ip.setSize   = recv_size;
    ip.setParam  = recv_param;
    ip.sendLine  = recv_line;
    ip.setMap    = recv_map;
    /* The whole picture comes inside this call. What it returns is not
       documented and no saver here has relied on it: the callbacks tell. */
    local->sendData(local->priv_data, &ip, 0);

    if (r.status == IPSTAT_OK && r.rows == 0) r.status = IPSTAT_FAILED;
    if (r.status != IPSTAT_OK) lwf_image_free(out);
    return local->result = r.status;
}

void lwf_image_free(LWFImage *img)
{
    if (!img) return;
    free(img->pixels);
    memset(img, 0, sizeof *img);
}

/* ---- animation savers --------------------------------------------------- */

int lwf_gather_open(LWFFrameGather *g, int w, int h, int is_float)
{
    memset(g, 0, sizeof *g);
    if (w <= 0 || h <= 0) return 0;
    g->width = w;
    g->height = h;
    g->is_float = is_float ? 1 : 0;
    g->row_bytes = packed_row(w, 1, g->is_float);
    for (int i = 0; i < 4; ++i) {
        g->plane[i] = calloc((size_t)h, g->row_bytes);
        if (!g->plane[i]) {
            lwf_gather_close(g);
            return 0;
        }
    }
    return 1;
}

void lwf_gather_begin(LWFFrameGather *g)
{
    g->rows = 0;
}

int lwf_gather_row(LWFFrameGather *g, const void *r, const void *gr, const void *b, const void *a)
{
    if (!g->plane[0]) return 0;                 /* not open */
    if (g->rows >= g->height) g->rows = 0;      /* the last frame was complete */
    if (g->rows == 0) g->has_alpha = a != NULL;

    const void *src[4] = { r, gr, b, a };
    size_t at = (size_t)g->rows * g->row_bytes;
    for (int i = 0; i < 4; ++i) {
        unsigned char *dst = (unsigned char *)g->plane[i] + at;
        if (src[i]) {
            memcpy(dst, src[i], g->row_bytes);
        } else if (i < 3) {
            memset(dst, 0, g->row_bytes);
        } else if (g->is_float) {
            for (int x = 0; x < g->width; ++x) ((float *)(void *)dst)[x] = 1.0f;
        } else {
            memset(dst, 255, g->row_bytes);
        }
    }
    return ++g->rows == g->height;
}

void lwf_gather_close(LWFFrameGather *g)
{
    if (!g) return;
    for (int i = 0; i < 4; ++i) free(g->plane[i]);
    memset(g, 0, sizeof *g);
}

/* ---- the host ----------------------------------------------------------- */

static const char *file_name(const char *path)
{
    const char *name = path ? path : "";
    for (const char *s = name; *s; ++s)
        if (*s == '/' || *s == '\\' || *s == ':') name = s + 1;
    return name;
}

static void report(GlobalFunc *global, const char *verb, const char *format,
                   const char *path, const char *reason)
{
    LWMessageFuncs *msg = global ? (LWMessageFuncs *)global(LWMESSAGEFUNCS_GLOBAL, GFUSE_TRANSIENT) : NULL;
    if (!msg || !msg->error) return;
    char line[1024];
    snprintf(line, sizeof line, "%s: can't %s %s - %s", format && *format ? format : "Image",
             verb, file_name(path), reason && *reason ? reason : "unknown error");
    msg->error(line, NULL);
}

void lwf_report_load_error(GlobalFunc *global, const char *format, const char *path, const char *reason)
{
    report(global, "load", format, path, reason);
}

void lwf_report_save_error(GlobalFunc *global, const char *format, const char *path, const char *reason)
{
    report(global, "save", format, path, reason);
}

double lwf_video_fps(GlobalFunc *global)
{
    const LWSceneInfo *si = global ? (const LWSceneInfo *)global(LWSCENEINFO_GLOBAL, GFUSE_TRANSIENT) : NULL;
    double fps = si && si->framesPerSecond > 0.0 ? si->framesPerSecond : 30.0;
    if (si && si->frameStep > 1) fps /= (double)si->frameStep;
    return fps;
}

int lwf_output_is_linear(GlobalFunc *global)
{
    const LWColorSpaceFuncs *cs = global ? (const LWColorSpaceFuncs *)global(LWCOLORSPACEFUNCS_GLOBAL, GFUSE_TRANSIENT) : NULL;
    return cs && cs->getColorSpace && cs->getColorSpace(LW_COLORSPACE_OUTPUT) == lwcs_linear;
}
