/*
 * avif_loader.c - LightWave "ImageLoader" server for AVIF, via libavif.
 *
 * 8-bit AVIF -> RGBA32 / RGB24; >8-bit (HDR) -> RGBAFP / RGBFP. The user picks
 * the input colour space per-clip in the Image Editor.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "avifbridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
AvifLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    AvifImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    if (!avifbridge_is_avif(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = '\0';
    if (!avifbridge_load(local->filename, &img, err, sizeof(err)) ||
        (!img.rgba8 && !img.rgbaf)) {
        ap_report_load_error(global, "AVIF", local->filename, err);
        local->result = IPSTAT_BADFILE;
        avifbridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.is_hdr ? (void *)img.rgbaf : (void *)img.rgba8, img.is_hdr,
                 img.width, img.height, img.has_alpha);
    avifbridge_free(&img);
    return AFUNC_OK;
}
