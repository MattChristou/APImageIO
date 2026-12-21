/*
 * jxlbridge.c - libjxl decode behind the jxlbridge.h C boundary.
 *
 * libjxl is linked statically (/MT) with its helpers: jxl_threads (worker
 * pool), jxl_cms (colour management, over lcms2), highway and brotli.
 */

#include "jxlbridge.h"

/* Static libjxl: without these the cms/threads headers ask for dllimport. */
#ifndef JXL_CMS_STATIC_DEFINE
#define JXL_CMS_STATIC_DEFINE
#endif
#ifndef JXL_THREADS_STATIC_DEFINE
#define JXL_THREADS_STATIC_DEFINE
#endif

#include <jxl/decode.h>
#include <jxl/cms.h>
#include <jxl/resizable_parallel_runner.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* Largest picture we will allocate for: 16384 x 16384 (4 GB as float RGBA). */
#define JXL_MAX_PIXELS ((size_t)16384 * 16384)

/* fopen that takes a UTF-8 name on Windows too; falls back to the ANSI name. */
static FILE *open_rb(const char *filename)
{
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filename, -1, NULL, 0);
    if (n > 0) {
        wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
        if (w) {
            FILE *fp = NULL;
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filename, -1, w, n) > 0)
                fp = _wfopen(w, L"rb");
            free(w);
            if (fp) return fp;
        }
    }
#endif
    return fopen(filename, "rb");
}

/* Read an entire file into a malloc'd buffer. Caller frees. */
static unsigned char *read_file(const char *filename, size_t *out_size)
{
    FILE *fp = open_rb(filename);
    unsigned char *buf;
    long sz;
    if (!fp) return 0;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 0; }
    sz = ftell(fp);
    if (sz <= 0) { fclose(fp); return 0; }
    rewind(fp);
    buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return 0; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) { free(buf); fclose(fp); return 0; }
    fclose(fp);
    *out_size = (size_t)sz;
    return buf;
}

static int has_jxl_extension(const char *filename)
{
    size_t n = strlen(filename);
    const char *e;
    if (n < 4) return 0;
    e = filename + n - 4;
    return e[0] == '.' &&
           (e[1] == 'j' || e[1] == 'J') &&
           (e[2] == 'x' || e[2] == 'X') &&
           (e[3] == 'l' || e[3] == 'L');
}

int jxlbridge_is_jxl(const char *filename)
{
    FILE *fp;
    unsigned char m[12];
    size_t got;
    JxlSignature sig;

    if (!filename) return 0;
    if (has_jxl_extension(filename)) return 1;
    fp = open_rb(filename);
    if (!fp) return 0;
    got = fread(m, 1, sizeof(m), fp);
    fclose(fp);
    sig = JxlSignatureCheck(m, got);
    return sig == JXL_SIG_CODESTREAM || sig == JXL_SIG_CONTAINER;
}

/* sRGB primaries + D65; transfer sRGB or linear; RGB or grey. */
static void set_srgb(JxlColorEncoding *ce, int gray, int linear)
{
    memset(ce, 0, sizeof(*ce));
    ce->color_space       = gray ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB;
    ce->white_point       = JXL_WHITE_POINT_D65;
    ce->primaries         = JXL_PRIMARIES_SRGB;
    ce->transfer_function = linear ? JXL_TRANSFER_FUNCTION_LINEAR : JXL_TRANSFER_FUNCTION_SRGB;
    ce->rendering_intent  = linear ? JXL_RENDERING_INTENT_RELATIVE : JXL_RENDERING_INTENT_PERCEPTUAL;
}

#define FAIL(msg) do { if (err) snprintf(err, errlen, "%s", msg); goto done; } while (0)

int jxlbridge_load(const char *filename, JxlImage *out, char *err, int errlen)
{
    unsigned char *data = NULL;
    size_t size = 0;
    JxlDecoder *dec = NULL;
    void *runner = NULL;
    JxlBasicInfo info;
    JxlPixelFormat fmt;
    void *decoded = NULL;      /* what libjxl writes into (nch channels) */
    void *rgba = NULL;         /* what we hand back (4 channels) */
    size_t npix = 0, bufsize = 0, i;
    int nch = 4, gray = 0, ok = 0, have_info = 0, have_image = 0, decoded_owned = 0;
    JxlDecoderStatus st;

    if (!out) return 0;
    memset(&info, 0, sizeof(info));
    memset(&fmt, 0, sizeof(fmt));

    data = read_file(filename, &size);
    if (!data) FAIL("cannot read file");
    {
        JxlSignature sig = JxlSignatureCheck(data, size);
        if (sig != JXL_SIG_CODESTREAM && sig != JXL_SIG_CONTAINER)
            FAIL("not a JPEG XL file");
    }

    dec = JxlDecoderCreate(NULL);
    runner = JxlResizableParallelRunnerCreate(NULL);
    if (!dec || !runner) FAIL("out of memory");
    if (JxlDecoderSetParallelRunner(dec, JxlResizableParallelRunner, runner) != JXL_DEC_SUCCESS ||
        JxlDecoderSubscribeEvents(dec, JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING |
                                       JXL_DEC_FULL_IMAGE) != JXL_DEC_SUCCESS)
        FAIL("cannot start the JPEG XL decoder");
    JxlDecoderSetUnpremultiplyAlpha(dec, JXL_TRUE);
    JxlDecoderSetCms(dec, *JxlGetDefaultCms());
    /* The whole file goes in at once, but the input is deliberately not
       closed: libjxl then reports a short file as NEED_MORE_INPUT (which we
       can name) instead of a general error. */
    if (JxlDecoderSetInput(dec, data, size) != JXL_DEC_SUCCESS) FAIL("cannot start the JPEG XL decoder");

    for (;;) {
        st = JxlDecoderProcessInput(dec);
        if (st == JXL_DEC_ERROR) FAIL("the file is damaged or uses an unsupported JPEG XL feature");
        if (st == JXL_DEC_NEED_MORE_INPUT) FAIL("the file is cut short");
        if (st == JXL_DEC_SUCCESS) break;

        if (st == JXL_DEC_BASIC_INFO) {
            if (JxlDecoderGetBasicInfo(dec, &info) != JXL_DEC_SUCCESS) FAIL("cannot read the picture size");
            if (info.xsize == 0 || info.ysize == 0) FAIL("the picture is empty");
            npix = (size_t)info.xsize * info.ysize;
            if (npix > JXL_MAX_PIXELS) FAIL("the picture is larger than 16384 x 16384 pixels");
            JxlResizableParallelRunnerSetThreads(
                runner, JxlResizableParallelRunnerSuggestThreads(info.xsize, info.ysize));
            gray           = info.num_color_channels == 1;
            out->has_alpha = info.alpha_bits > 0;
            out->is_float  = info.bits_per_sample > 8 || info.exponent_bits_per_sample > 0;
            nch = (gray ? 1 : 3) + (out->has_alpha ? 1 : 0);
            have_info = 1;
        } else if (st == JXL_DEC_COLOR_ENCODING) {
            /* Ask for sRGB (linear sRGB for float files). libjxl honours this
               for lossy (XYB) files; lossless files come through in their
               own colour space (libjxl 0.11 does not convert them, CMS or
               not). Either way, report what the pixels actually are. */
            JxlColorEncoding ce, got;
            set_srgb(&ce, gray, info.exponent_bits_per_sample > 0);
            (void)JxlDecoderSetOutputColorProfile(dec, &ce, NULL, 0);
            if (JxlDecoderGetColorAsEncodedProfile(dec, JXL_COLOR_PROFILE_TARGET_DATA, &got) == JXL_DEC_SUCCESS)
                out->is_linear = got.transfer_function == JXL_TRANSFER_FUNCTION_LINEAR;
            else
                out->is_linear = info.exponent_bits_per_sample > 0;   /* ICC-only file: best guess */
        } else if (st == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            size_t want, elem;
            if (!have_info || rgba) FAIL("the file is damaged");   /* rgba: a second buffer request */
            fmt.num_channels = (uint32_t)nch;
            fmt.data_type    = out->is_float ? JXL_TYPE_FLOAT : JXL_TYPE_UINT8;
            fmt.endianness   = JXL_NATIVE_ENDIAN;
            fmt.align        = 0;
            elem = out->is_float ? sizeof(float) : 1;
            if (JxlDecoderImageOutBufferSize(dec, &fmt, &bufsize) != JXL_DEC_SUCCESS)
                FAIL("cannot size the picture buffer");
            want = npix * (size_t)nch * elem;
            if (bufsize < want) FAIL("the file is damaged");
            rgba = malloc(npix * 4 * elem);
            if (!rgba) FAIL("not enough memory for the picture");
            if (nch == 4) decoded = rgba;
            else {
                decoded = malloc(bufsize);
                if (!decoded) FAIL("not enough memory for the picture");
                decoded_owned = 1;
            }
            if (JxlDecoderSetImageOutBuffer(dec, &fmt, decoded, bufsize) != JXL_DEC_SUCCESS)
                FAIL("cannot set the picture buffer");
        } else if (st == JXL_DEC_FULL_IMAGE) {
            have_image = 1;
            break;              /* first frame only */
        }
    }
    if (!have_image || !rgba) FAIL("the file holds no picture");

    /* Expand grey / RGB to RGBA. */
    if (decoded_owned) {
        if (out->is_float) {
            const float *s = (const float *)decoded;
            float *d = (float *)rgba;
            for (i = 0; i < npix; ++i, d += 4) {
                if (gray) { d[0] = d[1] = d[2] = s[0]; d[3] = out->has_alpha ? s[1] : 1.0f; }
                else      { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 1.0f; }
                s += nch;
            }
        } else {
            const unsigned char *s = (const unsigned char *)decoded;
            unsigned char *d = (unsigned char *)rgba;
            for (i = 0; i < npix; ++i, d += 4) {
                if (gray) { d[0] = d[1] = d[2] = s[0]; d[3] = out->has_alpha ? s[1] : 255; }
                else      { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; }
                s += nch;
            }
        }
    }

    out->width  = (int)info.xsize;
    out->height = (int)info.ysize;
    if (out->is_float) out->rgbaf = (float *)rgba;
    else               out->rgba8 = (unsigned char *)rgba;
    rgba = NULL;
    ok = 1;

done:
    if (decoded_owned) free(decoded);
    free(rgba);
    if (dec) JxlDecoderDestroy(dec);
    if (runner) JxlResizableParallelRunnerDestroy(runner);
    free(data);
    return ok;
}

void jxlbridge_free(JxlImage *img)
{
    if (!img) return;
    free(img->rgba8); img->rgba8 = NULL;
    free(img->rgbaf); img->rgbaf = NULL;
}
