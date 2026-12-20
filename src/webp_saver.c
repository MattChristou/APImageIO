/*
 * webp_saver.c - LightWave "ImageSaver" servers for WebP, via libwebp.
 *
 * We request RGBA32 from LightWave (it converts whatever the source image is),
 * accumulate the frame, then encode to WebP on completion. Two servers are
 * registered for the lossy / lossless choice (LightWave-idiomatic, like the
 * stock LW_OpenEXR_RGBAFP / RGBAHALF saver variants).
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>

#include "lwf/lwf_imageio.h"
#include "webpbridge.h"
#include "ap_report.h"

static int webp_save_impl(GlobalFunc *global, LWImageSaverLocal *local, int lossless, float quality)
{
    LWFImage img;
    char err[256] = "";

    if (lwf_image_receive(local, 4, 0, &img) != IPSTAT_OK) return AFUNC_OK;
    if (!webpbridge_save(local->filename, img.pixels, img.width, img.height, 1,
                         lossless, quality, err, sizeof(err))) {
        ap_report_save_error(global, "WebP", local->filename, err);
        local->result = IPSTAT_FAILED;
    }
    lwf_image_free(&img);
    return AFUNC_OK;
}

XCALL_(int)
WebpSaverLossless(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return webp_save_impl(global, (LWImageSaverLocal *)vlocal, 1, 100.0f);
}

XCALL_(int)
WebpSaverLossy100(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return webp_save_impl(global, (LWImageSaverLocal *)vlocal, 0, 100.0f);
}

XCALL_(int)
WebpSaverLossy90(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return webp_save_impl(global, (LWImageSaverLocal *)vlocal, 0, 90.0f);
}

XCALL_(int)
WebpSaverLossy75(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return webp_save_impl(global, (LWImageSaverLocal *)vlocal, 0, 75.0f);
}
