/*
 * avif_saver.c - LightWave "ImageSaver" servers for AVIF (8-bit), via libavif.
 *
 * Requests RGBA32 from LightWave, accumulates the frame, encodes on completion.
 * Registered as quality variants (Lossless / q90 / q60), LightWave-idiomatic.
 */

#include <lwserver.h>
#include <lwimageio.h>
#include <lwhost.h>

#include "lwf/lwf_imageio.h"
#include "avifbridge.h"
#include "ap_report.h"

static int avif_save_impl(GlobalFunc *global, LWImageSaverLocal *local, int quality)
{
    LWFImage img;
    char err[256] = "";

    if (lwf_image_receive(local, 4, 0, &img) != IPSTAT_OK) return AFUNC_OK;
    if (!avifbridge_save(local->filename, img.pixels, img.width, img.height, 1,
                         quality, err, sizeof(err))) {
        ap_report_save_error(global, "AVIF", local->filename, err);
        local->result = IPSTAT_FAILED;
    }
    lwf_image_free(&img);
    return AFUNC_OK;
}

XCALL_(int)
AvifSaverLossless(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return avif_save_impl(global, (LWImageSaverLocal *)vlocal, 100);
}

XCALL_(int)
AvifSaverQ90(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return avif_save_impl(global, (LWImageSaverLocal *)vlocal, 90);
}

XCALL_(int)
AvifSaverQ60(int version, GlobalFunc *global, void *vlocal, void *serverData)
{
    (void)serverData;
    if (version != LWIMAGESAVER_VERSION) return AFUNC_BADVERSION;
    return avif_save_impl(global, (LWImageSaverLocal *)vlocal, 60);
}
