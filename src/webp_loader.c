/*
 * webp_loader.c - LightWave "ImageLoader" server for WebP, via libwebp.
 *
 * WebP is 8-bit RGBA; delivered as RGBA32 (when the file has alpha) or RGB24.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "webpbridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
WebpLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    WebpImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    if (!webpbridge_is_webp(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = '\0';
    if (!webpbridge_load(local->filename, &img, err, sizeof(err)) || !img.rgba) {
        ap_report_load_error(global, "WebP", local->filename, err);
        local->result = IPSTAT_BADFILE;
        webpbridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.rgba, 0,
                 img.width, img.height, img.has_alpha);
    webpbridge_free(&img);
    return AFUNC_OK;
}
