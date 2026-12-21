/*
 * jxl_loader.c - LightWave "ImageLoader" server for JPEG XL, via libjxl.
 *
 * 8-bit -> RGBA32 / RGB24; deeper integer -> RGBAFP / RGBFP (sRGB-encoded);
 * float -> RGBAFP / RGBFP (linear). See jxlbridge.h for colour handling.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "jxlbridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
JxlLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    JxlImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    if (!jxlbridge_is_jxl(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = '\0';
    if (!jxlbridge_load(local->filename, &img, err, sizeof(err)) ||
        (!img.rgba8 && !img.rgbaf)) {
        ap_report_load_error(global, "JPEG XL", local->filename, err);
        local->result = IPSTAT_BADFILE;
        jxlbridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.is_float ? (void *)img.rgbaf : (void *)img.rgba8, img.is_float,
                 img.width, img.height, img.has_alpha);
    jxlbridge_free(&img);
    return AFUNC_OK;
}
