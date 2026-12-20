/*
 * ap_send.h - hand a decoded picture to LightWave.
 *
 * Every bridge decodes to packed RGBA, top row first, 8-bit or float, and says
 * whether the alpha means anything; a picture without one goes out as RGB.
 */

#ifndef AP_SEND_H
#define AP_SEND_H

#include "lwf/lwf_imageio.h"

/* Sets local->result. `rgba` is only read. */
static void ap_send_rgba(LWImageLoaderLocal *local, const void *rgba, int is_float,
                         int width, int height, int has_alpha)
{
    LWFImage img = { 0 };
    img.width      = width;
    img.height     = height;
    img.channels   = 4;
    img.is_float   = is_float;
    img.drop_alpha = !has_alpha;
    img.pixels     = (void *)rgba;
    lwf_image_send(local, &img);
}

#endif /* AP_SEND_H */
