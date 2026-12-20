/*
 * oiio_saver.c - LightWave "ImageSaver" servers backed by OpenImageIO.
 *
 * Covers the high-bit-depth / DCC-interchange formats LW can't write itself:
 *   - TIFF 16-bit and TIFF float (32-bit) - high-precision interchange
 *   - DPX                                  - film/online finishing (16-bit)
 *   - HDR (Radiance RGBE)                  - HDRI / environment maps
 *
 * We request LWIMTYP_RGBAFP so LightWave hands us the full-precision float
 * buffer (HDR preserved); oiiobridge_save picks the on-disk format from the
 * filename extension and quantises to the requested bit depth. The float
 * buffer is passed through unchanged (same convention as the stock LW EXR
 * float saver: scene-linear floats).
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>
#include <lwgeneric.h>          /* EXR-compression command (LayoutGeneric) */
#include <stdlib.h>
#include <string.h>

#include "lwf/lwf_imageio.h"
#include "oiiobridge.h"
#include "ap_prefs.h"
#include "ap_report.h"
#include "exr_session.h"       /* shared per-render EXR compression override */

/* Take LightWave's float RGBA picture (free it with lwf_image_free). Sets and
 * returns local->result. Shared by every OIIO saver. Also applies the engine
 * prefs (thread count, cache). */
static int oiio_receive(GlobalFunc *global, LWImageSaverLocal *local, LWFImage *img)
{
    APImageIOPrefs prefs;
    OiioConfig cfg;

    apprefs_read(global, &prefs);
    cfg.cache_mb           = prefs.cache_mb;
    cfg.threads            = prefs.threads;
    cfg.automip            = prefs.automip;
    cfg.raw_use_camera_wb  = prefs.raw_use_camera_wb;
    cfg.raw_auto_bright    = prefs.raw_auto_bright;
    cfg.raw_highlight_mode = prefs.raw_highlight_mode;
    oiiobridge_configure(&cfg);

    return lwf_image_receive(local, 4, 1, img);
}

/* nchan = 3 (RGB) or 4 (RGBA); bitdepth = 8/16/32 (32 = float). `format` names
 * the saver in an error message. */
static int oiio_save_impl(GlobalFunc *global, LWImageSaverLocal *local, const char *format,
                          int nchan, int bitdepth)
{
    LWFImage img;
    char err[256] = "";

    if (oiio_receive(global, local, &img) != IPSTAT_OK) return AFUNC_OK;
    if (!oiiobridge_save(local->filename, img.pixels, img.width, img.height,
                         nchan, bitdepth, err, sizeof(err))) {
        ap_report_save_error(global, format, local->filename, err);
        local->result = IPSTAT_FAILED;
    }
    lwf_image_free(&img);
    return AFUNC_OK;
}

XCALL_(int)
OiioSaverTiff16(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "TIFF", 4, 16);
}

XCALL_(int)
OiioSaverTiffFloat(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "TIFF", 4, 32);
}

XCALL_(int)
OiioSaverDpx(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* DPX is an RGB film format; 16-bit on disk. */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "DPX", 3, 16);
}

XCALL_(int)
OiioSaverHdr(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* Radiance RGBE: float in, RGB only (no alpha). */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "HDR", 3, 32);
}

XCALL_(int)
OiioSaverFits(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* FITS: scientific float, RGB. */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "FITS", 3, 32);
}

XCALL_(int)
OiioSaverIco(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* Windows icon: 8-bit RGBA. */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "ICO", 4, 8);
}

XCALL_(int)
OiioSaverIff(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* Maya IFF: 8-bit RGBA. */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "IFF", 4, 8);
}

XCALL_(int)
OiioSaverPnm(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* PNM/PPM: 8-bit RGB. */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "PNM", 3, 8);
}

XCALL_(int)
OiioSaverZfile(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    /* Zfile: float (depth-oriented format; written from the float buffer). */
    return oiio_save_impl(global, (LWImageSaverLocal *)vlocal, "Zfile", 4, 32);
}

/* OpenEXR saver: RGBA half/float with a chosen compression. Compression comes
 * from the per-render command override if set, else the EXR pref; bit depth
 * (half vs float) from the pref. This is the saver the Render Pass Manager
 * points its AOV buffers at to control compression per pass. */
XCALL_(int)
OiioSaverExr(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWImageSaverLocal *local = (LWImageSaverLocal *)vlocal;
    LWFImage       img;
    APImageIOPrefs prefs;
    char err[256] = "";
    char comp[32];
    (void)serverData;

    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;

    apprefs_read(global, &prefs);
    if (ap_exr_compression()[0]) {                     /* command override wins */
        strncpy(comp, ap_exr_compression(), sizeof comp - 1);
    } else {
        strncpy(comp, apprefs_exr_compression_name(prefs.exr_compression), sizeof comp - 1);
    }
    comp[sizeof comp - 1] = '\0';

    if (oiio_receive(global, local, &img) != IPSTAT_OK) return AFUNC_OK;
    {
        int half = (ap_exr_half() >= 0) ? ap_exr_half() : prefs.exr_half;  /* override > pref */
        if (!oiiobridge_save_exr(local->filename, img.pixels, img.width, img.height,
                                 4, half, comp, err, sizeof(err))) {
            ap_report_save_error(global, "OpenEXR", local->filename, err);
            local->result = IPSTAT_FAILED;
        }
    }
    lwf_image_free(&img);
    return AFUNC_OK;
}

/* "APImageIO_EXRCompression <name>" command -- sets the per-render EXR
 * compression the saver uses next. Argument is an OIIO compression name
 * ("zip"/"piz"/"dwaa"/...); empty argument clears the override (revert to pref).
 * Invoked by the Render Pass Manager before each pass, or by the user. */
XCALL_(int)
ApExrCompressionCmd(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWLayoutGeneric *lg = (LWLayoutGeneric *)vlocal;
    (void)global; (void)serverData;
    if (version != LWLAYOUTGENERIC_VERSION) return AFUNC_BADVERSION;
    if (lg && lg->commandArguments)
        ap_exr_set_compression(lg->commandArguments(lg->data));
    else
        ap_exr_set_compression("");
    return AFUNC_OK;
}

/* "APImageIO_EXRBitDepth <0|1>" command -- 1 = 16-bit half, 0 = 32-bit float;
 * empty argument clears the override (revert to the pref). */
XCALL_(int)
ApExrBitDepthCmd(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    LWLayoutGeneric *lg = (LWLayoutGeneric *)vlocal;
    (void)global; (void)serverData;
    if (version != LWLAYOUTGENERIC_VERSION) return AFUNC_BADVERSION;
    if (lg && lg->commandArguments) {
        LWCStringUTF8 a = lg->commandArguments(lg->data);
        ap_exr_set_half((a && a[0]) ? (atoi(a) ? 1 : 0) : -1);
    } else {
        ap_exr_set_half(-1);
    }
    return AFUNC_OK;
}
