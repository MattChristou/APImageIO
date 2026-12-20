/*
 * svg_loader.c - LightWave "ImageLoader" server for SVG, via lunasvg.
 *
 * Rasterizes the SVG to 8-bit RGBA (with alpha) at its intrinsic size and
 * delivers RGBA32. Loader only.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "svgbridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
SvgLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    SvgImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    if (!svgbridge_is_svg(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = '\0';
    if (!svgbridge_load(local->filename, &img, err, sizeof(err)) || !img.rgba) {
        ap_report_load_error(global, "SVG", local->filename, err);
        local->result = IPSTAT_BADFILE;
        svgbridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.rgba, 0,
                 img.width, img.height, 1);
    svgbridge_free(&img);
    return AFUNC_OK;
}
