/*
 * kra_loader.c - LightWave "ImageLoader" server for Krita .kra and OpenRaster
 * .ora documents. LightWave has no built-in loader for either, so this claims
 * them outright (no SRVTAG_REPLACES needed); anything else returns NOREC.
 *
 * Loading the working file directly is what makes the Krita live-texture link
 * work without an export step: Krita saves, LWImageList replace() re-reads.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "krabridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
KraLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    KraImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    if (!krabridge_is_kra(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = 0;
    if (!krabridge_load(local->filename, &img, err, sizeof(err))) {
        ap_report_load_error(global, "Krita/OpenRaster", local->filename, err);
        local->result = IPSTAT_BADFILE;
        krabridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.is_float ? (void *)img.rgbaf : (void *)img.rgba8, img.is_float,
                 img.width, img.height, img.has_alpha);
    krabridge_free(&img);
    return AFUNC_OK;
}
