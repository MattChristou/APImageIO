/*
 * exr_loader.c - LightWave "ImageLoader" server backed by OpenEXRCore.
 *
 * Reads EXR files (including DWAA/DWAB-compressed and multi-layer files that
 * LightWave's stock loader rejects) via the exrbridge boundary, then streams
 * the resolved RGBA(F) image to LightWave through the ImageLoader protocol.
 *
 * Float delivery (LWIMTYP_RGBAFP / RGBFP) preserves the full HDR range; EXR
 * data is scene-linear and handed over unmodified.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "exrbridge.h"
#include "ap_send.h"
#include "ap_report.h"

XCALL_(int)
ExrLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    ExrImage img;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    /* Claim only EXRs; let other loaders handle everything else. */
    if (!exrbridge_is_exr(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    memset(&img, 0, sizeof(img));
    err[0] = '\0';
    if (!exrbridge_load(local->filename, &img, err, sizeof(err)) || !img.rgba) {
        /* Recognised as EXR but could not be decoded. */
        ap_report_load_error(global, "OpenEXR", local->filename, err);
        local->result = IPSTAT_BADFILE;
        exrbridge_free(&img);
        return AFUNC_OK;
    }

    /* Note: deliberately NOT signalling LWIMPAR_GAMMA. LightWave already treats
       float EXR data as scene-linear; an explicit gamma setParam on the loader
       protocol made LW reject the image (load error). */
    ap_send_rgba(local, img.rgba, 1,
                 img.width, img.height, img.has_alpha);
    exrbridge_free(&img);
    return AFUNC_OK;
}
