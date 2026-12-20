/*
 * png_loader.c - LightWave "ImageLoader" server that intercepts ONLY 16-bit
 * PNGs (which the built-in loader truncates to 8-bit) and delivers them as
 * float to preserve precision. All other PNGs return NOREC so the built-in
 * loader keeps handling them unchanged.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "pngbridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
PngLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    PngImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    /* Only claim 16-bit PNGs; let the built-in loader handle everything else. */
    if (!pngbridge_is_png16(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = '\0';
    if (!pngbridge_load16(local->filename, &img, err, sizeof(err)) || !img.rgba) {
        ap_report_load_error(global, "PNG 16-bit", local->filename, err);
        local->result = IPSTAT_BADFILE;
        pngbridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.rgba, 1,
                 img.width, img.height, img.has_alpha);
    pngbridge_free(&img);
    return AFUNC_OK;
}
