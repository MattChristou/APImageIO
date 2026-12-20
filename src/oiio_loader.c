/*
 * oiio_loader.c - LightWave "ImageLoader" server backed by OpenImageIO.
 *
 * Catch-all loader for the formats our dedicated loaders don't cover (TIFF,
 * DPX, Cineon, PSD, HDR, JPEG-2000, Targa, DDS, JPEG XL, camera RAW, ...).
 * Gated by extension so it never steals files the built-ins or our EXR/WebP/
 * AVIF/PNG16/SVG loaders handle. 8-bit -> RGBA32; higher/float -> RGBAFP.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <string.h>

#include "oiiobridge.h"
#include "ap_send.h"
#include "ap_prefs.h"

XCALL_(int)
OiioLoader(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageLoaderLocal *local = (LWImageLoaderLocal *)vlocal;
    OiioImage img;
    APImageIOPrefs prefs;
    OiioConfig cfg;
    char err[256];

    (void)serverData;

    if (version != LWIMAGELOADER_VERSION)
        return AFUNC_BADVERSION;

    if (!oiiobridge_can_load(local->filename)) {
        local->result = IPSTAT_NOREC;
        return AFUNC_OK;
    }

    /* Pull the engine/RAW settings from Preferences, apply the process-wide
       ones, and hand the per-decode ones to the load. */
    apprefs_read(global, &prefs);
    cfg.cache_mb           = prefs.cache_mb;
    cfg.threads            = prefs.threads;
    cfg.automip            = prefs.automip;
    cfg.raw_use_camera_wb  = prefs.raw_use_camera_wb;
    cfg.raw_auto_bright    = prefs.raw_auto_bright;
    cfg.raw_highlight_mode = prefs.raw_highlight_mode;
    oiiobridge_configure(&cfg);

    memset(&img, 0, sizeof(img));
    if (!oiiobridge_load(local->filename, &cfg, &img, err, sizeof(err)) ||
        (!img.rgba8 && !img.rgbaf)) {
        /* NOREC (not BADFILE) so LW falls through to a built-in loader for
           overlapping formats (e.g. ordinary 8-bit TIFF) we couldn't decode. */
        local->result = IPSTAT_NOREC;
        oiiobridge_free(&img);
        return AFUNC_OK;
    }

    ap_send_rgba(local, img.is_hdr ? (void *)img.rgbaf : (void *)img.rgba8, img.is_hdr,
                 img.width, img.height, img.has_alpha);
    oiiobridge_free(&img);
    return AFUNC_OK;
}
