/*
 * jxlbridge.h - C boundary over libjxl (JPEG XL still-image decode).
 *
 * What comes back:
 *   - 8-bit files              -> RGBA8, sRGB-encoded.
 *   - 9..16-bit integer files  -> float RGBA in 0..1, still sRGB-encoded (as
 *                                 the AVIF and 16-bit Krita loaders do).
 *   - float files (HDR)        -> float RGBA, linear, not clamped (as the EXR
 *                                 loader does).
 * Lossy files (stored as XYB) are converted to sRGB, or linear sRGB for float
 * files, whatever colour space they were made in. Lossless files come through
 * in their own colour space (libjxl 0.11 does not convert them), so the user
 * picks the input colour space in the Image Editor, as for AVIF. is_linear
 * says what the pixels really are. Grey is expanded to RGB; alpha is straight
 * (not premultiplied). An animation gives its first frame. The orientation
 * stored in the file is applied.
 *
 * The whole libjxl dependency is confined to jxlbridge.c.
 */

#ifndef JXLBRIDGE_H
#define JXLBRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct JxlImage_s {
    int             width;
    int             height;
    int             has_alpha;
    int             is_float;    /* 1 -> rgbaf valid; 0 -> rgba8 valid */
    int             is_linear;   /* 1 -> the pixels are linear, not sRGB-encoded */
    unsigned char  *rgba8;       /* w*h*4 bytes, row 0 = top, when !is_float */
    float          *rgbaf;       /* w*h*4 floats, row 0 = top, when is_float */
} JxlImage;

/* Recognition: .jxl extension, or the JPEG XL signature (bare codestream or
   ISO container). */
int  jxlbridge_is_jxl(const char *filename);

/* Decode `filename` (UTF-8) into `out` (caller-zeroed). Allocates one of
   rgba8/rgbaf. Returns 1 on success; 0 + message in err on failure. */
int  jxlbridge_load(const char *filename, JxlImage *out, char *err, int errlen);

/* Free whichever buffer the image owns. */
void jxlbridge_free(JxlImage *img);

#ifdef __cplusplus
}
#endif

#endif /* JXLBRIDGE_H */
