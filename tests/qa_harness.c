/* APImageIO regression harness. Links the real bridge sources (no LightWave
   needed) and checks the behaviour fixed or added in 0.3.0 / 0.4.0:
     - krabridge: .kra/.ora decode, byte-exact vs pypng; claim/reject rules
     - exrbridge: layer choice, no-RGB files, display window, no leak on throw
     - svgbridge: aspect-preserving size clamp
     - crypto_encode: Cryptomatte metadata key
     - jxlbridge: JPEG XL decode of files libjxl encodes here (8/16-bit,
       float, grey, alpha, lossy, colour conversion, bad files)
   Test files come from mk_kra.py / mk_exr.py (run_tests.bat runs them).
   Exit code = number of failed checks. */
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <mach/mach.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "exrbridge.h"
#include "svgbridge.h"
#include "krabridge.h"
#include "crypto_encode.h"
#include "exr_session.h"
#include "jxlbridge.h"
#include "ap_platform.h"   /* AP_PATH_SEP */

#define JXL_CMS_STATIC_DEFINE
#include <jxl/encode.h>
#include <jxl/cms.h>

#define D(f) "data/" f
#define B(f) "build/" f   /* generated at run time */

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...) do { if (cond) { g_pass++; printf("  PASS  "); } \
                              else { g_fail++; printf("  FAIL  "); } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static int approx(float a, float b) { return fabsf(a - b) < 1e-3f; }

/* ------------------------------------------------------------------ KRA */

static unsigned char *slurp(const char *f, size_t *n)
{
    FILE *fp = fopen(f, "rb"); unsigned char *b; long len;
    *n = 0;
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END); len = ftell(fp); fseek(fp, 0, SEEK_SET);
    b = (unsigned char *)malloc(len > 0 ? (size_t)len : 1);
    if (b) *n = fread(b, 1, (size_t)len, fp);
    fclose(fp);
    return b;
}

/* Decode and compare with <file>.expect (RGBA8, or big-endian RGBA16). */
static void kra_ok(const char *f, int w, int h, int alpha, int isfloat)
{
    KraImage im; char err[256] = "", ex[300]; size_t n, i, cnt, bad = 0;
    unsigned char *want;
    memset(&im, 0, sizeof im);
    if (!krabridge_is_kra(f)) { CHECK(0, "%s claimed", f); return; }
    if (!krabridge_load(f, &im, err, sizeof err)) { CHECK(0, "%s loads (%s)", f, err); return; }
    snprintf(ex, sizeof ex, "%s.expect", f);
    want = slurp(ex, &n);
    cnt = (size_t)im.width * im.height * 4;
    if (!want || n != cnt * (im.is_float ? 2 : 1)) bad = (size_t)-1;
    else if (im.is_float) {
        for (i = 0; i < cnt; ++i) {
            unsigned v = (unsigned)lrintf(im.rgbaf[i] * 65535.0f);
            if (v != ((unsigned)want[i * 2] << 8 | want[i * 2 + 1])) bad++;
        }
    } else bad = memcmp(im.rgba8, want, cnt) ? 1 : 0;
    CHECK(im.width == w && im.height == h && im.has_alpha == alpha && im.is_float == isfloat && bad == 0,
          "%-24s %dx%d alpha=%d float=%d pixels %s", f, im.width, im.height, im.has_alpha,
          im.is_float, bad == 0 ? "exact" : "DIFFER");
    free(want);
    krabridge_free(&im);
}

static void kra_reject(const char *f, int expect_claim, const char *errpart)
{
    KraImage im; char err[256] = "";
    int claimed = krabridge_is_kra(f), loaded = 0;
    memset(&im, 0, sizeof im);
    if (claimed) loaded = krabridge_load(f, &im, err, sizeof err);
    krabridge_free(&im);
    if (!expect_claim) CHECK(!claimed, "%-24s NOREC (left for other loaders)", f);
    else CHECK(claimed && !loaded && strstr(err, errpart),
               "%-24s BADFILE \"%s\"", f, err);
}

static size_t private_bytes(void);

/* ------------------------------------------------------------------ JXL */

static FILE *open_wb(const char *f)
{
#ifdef _WIN32
    wchar_t w[512];
    if (MultiByteToWideChar(CP_UTF8, 0, f, -1, w, 512) > 0) return _wfopen(w, L"wb");
#endif
    return fopen(f, "wb");
}

/* Encode `pix` (nch = 1 grey, 2 grey+alpha, 3 RGB, 4 RGBA) to a JPEG XL file.
   bits/expbits as in JxlBasicInfo; distance 0 = lossless. Returns bytes written. */
static size_t jx_write(const char *f, const void *pix, int w, int h, int nch, JxlDataType type,
                       int bits, int expbits, float distance, int linear)
{
    JxlEncoder *e = JxlEncoderCreate(NULL);
    JxlBasicInfo bi; JxlColorEncoding ce; JxlEncoderFrameSettings *fs;
    JxlPixelFormat pf; size_t elem, cap = 1 << 16, used = 0, avail; uint8_t *buf, *next;
    JxlEncoderStatus st; int alpha = (nch == 2 || nch == 4), gray = nch < 3;
    FILE *fp;

    pf.num_channels = (uint32_t)nch; pf.data_type = type; pf.endianness = JXL_NATIVE_ENDIAN; pf.align = 0;
    elem = type == JXL_TYPE_FLOAT ? 4 : type == JXL_TYPE_UINT16 ? 2 : 1;
    JxlEncoderSetCms(e, *JxlGetDefaultCms());
    JxlEncoderInitBasicInfo(&bi);
    bi.xsize = (uint32_t)w; bi.ysize = (uint32_t)h;
    bi.bits_per_sample = (uint32_t)bits; bi.exponent_bits_per_sample = (uint32_t)expbits;
    bi.num_color_channels = gray ? 1 : 3;
    bi.num_extra_channels = alpha ? 1 : 0;
    bi.alpha_bits = alpha ? (uint32_t)bits : 0; bi.alpha_exponent_bits = alpha ? (uint32_t)expbits : 0;
    bi.uses_original_profile = distance == 0.0f ? JXL_TRUE : JXL_FALSE;
    if (JxlEncoderSetBasicInfo(e, &bi) != JXL_ENC_SUCCESS) { JxlEncoderDestroy(e); return 0; }
    if (linear) JxlColorEncodingSetToLinearSRGB(&ce, gray ? JXL_TRUE : JXL_FALSE);
    else        JxlColorEncodingSetToSRGB(&ce, gray ? JXL_TRUE : JXL_FALSE);
    JxlEncoderSetColorEncoding(e, &ce);
    fs = JxlEncoderFrameSettingsCreate(e, NULL);
    if (distance == 0.0f) JxlEncoderSetFrameLossless(fs, JXL_TRUE);
    else                  JxlEncoderSetFrameDistance(fs, distance);
    if (JxlEncoderAddImageFrame(fs, &pf, pix, (size_t)w * h * nch * elem) != JXL_ENC_SUCCESS) {
        JxlEncoderDestroy(e); return 0;
    }
    JxlEncoderCloseInput(e);
    buf = (uint8_t *)malloc(cap);
    for (;;) {
        next = buf + used; avail = cap - used;
        st = JxlEncoderProcessOutput(e, &next, &avail);
        used = (size_t)(next - buf);
        if (st != JXL_ENC_NEED_MORE_OUTPUT) break;
        cap *= 2; buf = (uint8_t *)realloc(buf, cap);
    }
    JxlEncoderDestroy(e);
    if (st != JXL_ENC_SUCCESS) { free(buf); return 0; }
    fp = open_wb(f);
    if (fp) { fwrite(buf, 1, used, fp); fclose(fp); } else used = 0;
    free(buf);
    return used;
}

static void jx_write_bytes(const char *f, const void *b, size_t n)
{
    FILE *fp = open_wb(f);
    if (fp) { fwrite(b, 1, n, fp); fclose(fp); }
}

static int jx_load(const char *f, JxlImage *im, char *err)
{
    memset(im, 0, sizeof *im); err[0] = 0;
    return jxlbridge_load(f, im, err, 256);
}

static void jxl_tests(void)
{
    enum { W = 48, H = 32, N = W * H };
    static unsigned char rgba8[N * 4], rgb8[N * 3], g8[N], ga8[N * 2];
    static unsigned short rgb16[N * 3];
    static float rgbf[N * 3];
    JxlImage im; char err[256]; size_t i, bad, n; int x, y;
    unsigned char *file;

    for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) {
        i = (size_t)y * W + x;
        rgba8[i*4+0] = rgb8[i*3+0] = (unsigned char)(x * 5);
        rgba8[i*4+1] = rgb8[i*3+1] = (unsigned char)(y * 7);
        rgba8[i*4+2] = rgb8[i*3+2] = (unsigned char)((x * y) & 255);
        rgba8[i*4+3] = (unsigned char)(255 - x * 3);
        g8[i] = ga8[i*2] = (unsigned char)(x * 5 + y);
        ga8[i*2+1] = (unsigned char)(y * 8);
        rgb16[i*3+0] = (unsigned short)(x * 1361); rgb16[i*3+1] = (unsigned short)(y * 2029);
        rgb16[i*3+2] = (unsigned short)(65535 - x * 1000);
        rgbf[i*3+0] = x * 0.1f; rgbf[i*3+1] = y * 0.25f - 2.0f; rgbf[i*3+2] = 0.5f;
    }

    printf("[JXL] JPEG XL loader\n");
    jx_write(B("jx_rgba8.jxl"), rgba8, W, H, 4, JXL_TYPE_UINT8, 8, 0, 0.0f, 0);
    CHECK(jxlbridge_is_jxl(B("jx_rgba8.jxl")) && jx_load(B("jx_rgba8.jxl"), &im, err) && im.width == W &&
          im.height == H && im.has_alpha && !im.is_float && memcmp(im.rgba8, rgba8, sizeof rgba8) == 0,
          "RGBA 8-bit lossless -> RGBA8, pixels %s (%s)", im.rgba8 && memcmp(im.rgba8, rgba8, sizeof rgba8) == 0 ? "exact" : "DIFFER", err);
    jxlbridge_free(&im);

    jx_write(B("jx_rgb8.jxl"), rgb8, W, H, 3, JXL_TYPE_UINT8, 8, 0, 0.0f, 0);
    bad = 0;
    if (jx_load(B("jx_rgb8.jxl"), &im, err))
        for (i = 0; i < N; ++i)
            if (memcmp(im.rgba8 + i * 4, rgb8 + i * 3, 3) || im.rgba8[i * 4 + 3] != 255) bad++;
    CHECK(im.rgba8 && !im.has_alpha && bad == 0, "RGB 8-bit lossless -> opaque RGBA8, %zu wrong pixels (%s)", bad, err);
    jxlbridge_free(&im);

    jx_write(B("jx_gray8.jxl"), g8, W, H, 1, JXL_TYPE_UINT8, 8, 0, 0.0f, 0);
    bad = 0;
    if (jx_load(B("jx_gray8.jxl"), &im, err))
        for (i = 0; i < N; ++i) {
            const unsigned char *p = im.rgba8 + i * 4;
            if (p[0] != g8[i] || p[1] != g8[i] || p[2] != g8[i] || p[3] != 255) bad++;
        }
    CHECK(im.rgba8 && !im.has_alpha && bad == 0, "grey 8-bit -> grey RGB, %zu wrong pixels (%s)", bad, err);
    jxlbridge_free(&im);

    jx_write(B("jx_graya8.jxl"), ga8, W, H, 2, JXL_TYPE_UINT8, 8, 0, 0.0f, 0);
    bad = 0;
    if (jx_load(B("jx_graya8.jxl"), &im, err))
        for (i = 0; i < N; ++i) {
            const unsigned char *p = im.rgba8 + i * 4;
            if (p[0] != ga8[i*2] || p[2] != ga8[i*2] || p[3] != ga8[i*2+1]) bad++;
        }
    CHECK(im.rgba8 && im.has_alpha && bad == 0, "grey+alpha 8-bit -> RGBA, %zu wrong pixels (%s)", bad, err);
    jxlbridge_free(&im);

    jx_write(B("jx_rgb16.jxl"), rgb16, W, H, 3, JXL_TYPE_UINT16, 16, 0, 0.0f, 0);
    bad = 0;
    if (jx_load(B("jx_rgb16.jxl"), &im, err) && im.is_float)
        for (i = 0; i < N; ++i) {
            int c;
            for (c = 0; c < 3; ++c)
                if (fabsf(im.rgbaf[i*4+c] - rgb16[i*3+c] / 65535.0f) > 1e-5f) { bad++; break; }
            if (im.rgbaf[i*4+3] != 1.0f) bad++;
        }
    CHECK(im.rgbaf && im.is_float && !im.is_linear && bad == 0,
          "RGB 16-bit -> float 0..1 sRGB-encoded, %zu wrong pixels (%s)", bad, err);
    jxlbridge_free(&im);

    jx_write(B("jx_float.jxl"), rgbf, W, H, 3, JXL_TYPE_FLOAT, 32, 8, 0.0f, 1);
    bad = 0;
    if (jx_load(B("jx_float.jxl"), &im, err) && im.is_float)
        for (i = 0; i < N; ++i) {
            int c;
            for (c = 0; c < 3; ++c)
                if (fabsf(im.rgbaf[i*4+c] - rgbf[i*3+c]) > 1e-5f) { bad++; break; }
        }
    CHECK(im.rgbaf && im.is_float && im.is_linear && bad == 0,
          "float linear (values 0..4.7 and below 0) -> linear float, kept, %zu wrong pixels (%s)", bad, err);
    jxlbridge_free(&im);

    /* 8-bit files tagged linear sRGB. Lossy (XYB): libjxl converts to sRGB,
       128 -> ~188. Lossless: values kept as stored, reported as linear. */
    {
        static unsigned char flat[N * 3];
        memset(flat, 128, sizeof flat);
        jx_write(B("jx_linear8_lossy.jxl"), flat, W, H, 3, JXL_TYPE_UINT8, 8, 0, 0.5f, 1);
        CHECK(jx_load(B("jx_linear8_lossy.jxl"), &im, err) && im.rgba8 && !im.is_linear &&
              abs(im.rgba8[(N / 2) * 4] - 188) <= 2,
              "lossy file tagged linear -> converted to sRGB (128 -> %d, want ~188)", im.rgba8 ? im.rgba8[(N / 2) * 4] : -1);
        jxlbridge_free(&im);
        jx_write(B("jx_linear8.jxl"), flat, W, H, 3, JXL_TYPE_UINT8, 8, 0, 0.0f, 1);
        CHECK(jx_load(B("jx_linear8.jxl"), &im, err) && im.rgba8 && im.is_linear && im.rgba8[0] == 128,
              "lossless file tagged linear -> kept (128 -> %d), reported linear=%d", im.rgba8 ? im.rgba8[0] : -1, im.is_linear);
        jxlbridge_free(&im);
    }

    jx_write(B("jx_lossy.jxl"), rgb8, W, H, 3, JXL_TYPE_UINT8, 8, 0, 1.0f, 0);
    {
        double sum = 0;
        if (jx_load(B("jx_lossy.jxl"), &im, err))
            for (i = 0; i < N; ++i) { int c; for (c = 0; c < 3; ++c) sum += abs(im.rgba8[i*4+c] - rgb8[i*3+c]); }
        /* The test pattern has a hard sawtooth in blue, so distance 1 blurs it a little. */
        CHECK(im.rgba8 && !im.is_linear && sum / (N * 3.0) < 6.0,
              "lossy (XYB) 8-bit -> close to the source (mean error %.2f / 255)", sum / (N * 3.0));
        jxlbridge_free(&im);
    }

    /* Recognition and failures. */
    file = slurp(B("jx_rgba8.jxl"), &n);
    jx_write_bytes(B("jx_noext.bin"), file, n);
    CHECK(jxlbridge_is_jxl(B("jx_noext.bin")) && jx_load(B("jx_noext.bin"), &im, err),
          "no .jxl extension -> recognised by signature");
    jxlbridge_free(&im);
    jx_write_bytes(B("jx_cut.jxl"), file, n / 2);
    CHECK(!jx_load(B("jx_cut.jxl"), &im, err) && strstr(err, "cut short") && !im.rgba8,
          "truncated file -> error '%s'", err);
    jxlbridge_free(&im);
    jx_write_bytes(B("jx_fake.jxl"), "this is not a picture", 21);
    CHECK(jxlbridge_is_jxl(B("jx_fake.jxl")) && !jx_load(B("jx_fake.jxl"), &im, err) && strstr(err, "not a JPEG XL"),
          ".jxl that is not JPEG XL -> claimed, error '%s'", err);
    jxlbridge_free(&im);
    CHECK(!jxlbridge_is_jxl(D("plain_rgba.exr")) && !jxlbridge_is_jxl(D("missing.jxx")),
          "EXR / missing file not claimed");
    jx_write_bytes(B("jx_\xc3\xbcnicode.jxl"), file, n);
    CHECK(jx_load(B("jx_\xc3\xbcnicode.jxl"), &im, err) && im.width == W, "UTF-8 file name loads (%s)", err);
    jxlbridge_free(&im);
    {
        size_t before, after; int k, ok = 1;
        before = private_bytes();
        for (k = 0; k < 200; ++k) { if (jx_load(B("jx_cut.jxl"), &im, err)) ok = 0; jxlbridge_free(&im); }
        after = private_bytes();
        CHECK(ok && after < before + 16u * 1024 * 1024, "200 failed loads: memory grew %.1f MB",
              ((double)after - (double)before) / (1024.0 * 1024.0));
    }
    free(file);
}

/* ------------------------------------------------------------------ EXR */

static const float *px(const ExrImage *im, int x, int y) { return im->rgba + ((size_t)y * im->width + x) * 4; }
static int load(const char *f, ExrImage *im, char *err)
{
    memset(im, 0, sizeof *im); err[0] = 0;
    return exrbridge_load(f, im, err, 256);
}
static size_t private_bytes(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc;
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof pmc);
    return pmc.PrivateUsage;
#else
    task_vm_info_data_t vi;                        /* physical footprint = the */
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;  /* Activity Monitor number  */
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vi, &n) != KERN_SUCCESS) return 0;
    return (size_t)vi.phys_footprint;
#endif
}

int main(void)
{
    ExrImage im; char err[256]; const float *p;

    printf("[KRA] Krita / OpenRaster loader\n");
    kra_ok(D("k_rgba8.kra"),         64, 40, 1, 0);
    kra_ok(D("k_rgba8_deflate.kra"), 64, 40, 1, 0);
    kra_ok(D("k_rgb8.kra"),          64, 40, 0, 0);
    kra_ok(D("k_rgba16.kra"),        64, 40, 1, 1);
    kra_ok(D("k_rgb16.kra"),         64, 40, 0, 1);
    kra_ok(D("k_gray8.kra"),         64, 40, 0, 0);
    kra_ok(D("k_graya8.kra"),        64, 40, 1, 0);
    kra_ok(D("k_palette.kra"),       64, 40, 0, 0);
    kra_ok(D("k_rgba8.ora"),         64, 40, 1, 0);
    kra_ok(D("K_UPPER.KRA"),         64, 40, 0, 0);
    kra_ok(D("k_case.kra"),          64, 40, 0, 0);
    kra_reject(D("k_nomerged.kra"),  1, "no mergedimage.png");
    kra_reject(D("k_notpng.kra"),    1, "not a PNG");
    kra_reject(D("k_fake.kra"),      0, "");
    kra_reject(D("k_empty.kra"),     0, "");
    kra_reject(D("k_zipnotkra.zip"), 0, "");
    kra_reject(D("missing.kra"),     0, "");

    jxl_tests();

    printf("[EXR] layer choice\n");
    CHECK(load(D("blender_ao_combined.exr"), &im, err) && approx(px(&im, 5, 5)[0], 0.5f) && im.has_alpha,
          "Blender AO+Combined -> Combined (layer '%s')", im.layer);
    exrbridge_free(&im);
    CHECK(load(D("multipart_beauty.exr"), &im, err) && approx(px(&im, 5, 5)[0], 0.5f),
          "multipart AO|beauty -> beauty part");
    exrbridge_free(&im);
    CHECK(load(D("multipart_rgb_second.exr"), &im, err) && approx(px(&im, 5, 5)[0], 0.5f),
          "multipart Z|RGB -> RGB in part 1 (%s)", err);
    exrbridge_free(&im);
    CHECK(load(D("diffuse_specular.exr"), &im, err) && approx(px(&im, 5, 5)[0], 0.75f),
          "matcap diffuse+specular summed (layer '%s')", im.layer);
    exrbridge_free(&im);
    CHECK(load(D("plain_rgba.exr"), &im, err) && approx(px(&im, 5, 5)[0], 0.5f) && approx(px(&im, 5, 5)[3], 0.75f) && im.has_alpha,
          "plain RGBA unchanged");
    exrbridge_free(&im);

    printf("[EXR] files with no RGB layer\n");
    CHECK(load(D("y_only.exr"), &im, err) && approx(px(&im,3,3)[0], 0.3f) && approx(px(&im,3,3)[2], 0.3f) && !im.has_alpha,
          "Y-only -> grey 0.3, no alpha (%s)", err);
    exrbridge_free(&im);
    CHECK(load(D("y_alpha.exr"), &im, err) && approx(px(&im,3,3)[0], 0.3f) && approx(px(&im,3,3)[3], 0.6f) && im.has_alpha,
          "Y+A -> grey 0.3, alpha 0.6 (%s)", err);
    exrbridge_free(&im);
    CHECK(load(D("z_only.exr"), &im, err) && approx(px(&im,3,3)[0], 7.0f) && approx(px(&im,3,3)[2], 7.0f),
          "Z-only -> grey 7.0 (%s)", err);
    exrbridge_free(&im);

    printf("[EXR] display window\n");
    if (load(D("bbox_crop.exr"), &im, err)) {
        CHECK(im.width == 64 && im.height == 32, "bbox crop -> full 64x32 format (got %dx%d)", im.width, im.height);
        p = px(&im, 10, 4);  CHECK(approx(p[0], 1.0f), "inside box (10,4) = 1");
        p = px(&im, 25, 11); CHECK(approx(p[0], 1.0f), "inside box (25,11) = 1");
        p = px(&im, 9, 4);   CHECK(approx(p[0], 0.0f), "left of box = 0");
        p = px(&im, 26, 12); CHECK(approx(p[0], 0.0f), "past box = 0");
    } else CHECK(0, "bbox_crop loads (%s)", err);
    exrbridge_free(&im);
    if (load(D("overscan.exr"), &im, err)) {
        int x, y, bad = 0;
        CHECK(im.width == 64 && im.height == 32, "overscan -> cropped to 64x32 (got %dx%d)", im.width, im.height);
        for (y = 0; y < im.height; ++y) for (x = 0; x < im.width; ++x) if (!approx(px(&im,x,y)[0], 0.5f)) bad++;
        CHECK(bad == 0, "overscan ring removed (%d wrong pixels)", bad);
    } else CHECK(0, "overscan loads (%s)", err);
    exrbridge_free(&im);

    printf("[EXR] corrupt file: error, no leak\n");
    {
        int i, ok = 1; size_t before, after;
        CHECK(!load(D("big_truncated.exr"), &im, err), "truncated 2048^2 EXR rejected");
        exrbridge_free(&im);
        before = private_bytes();
        for (i = 0; i < 40; ++i) { if (load(D("big_truncated.exr"), &im, err)) ok = 0; exrbridge_free(&im); }
        after = private_bytes();
        CHECK(ok && after < before + 64u * 1024 * 1024,
              "40 failed loads: memory grew %.1f MB (a leak would be ~2560 MB)",
              ((double)after - (double)before) / (1024.0 * 1024.0));
        CHECK(load(D("big.exr"), &im, err) && im.width == 2048, "intact 2048^2 EXR loads");
        exrbridge_free(&im);
    }

    printf("[SVG] size clamp\n");
    {
        SvgImage s; memset(&s, 0, sizeof s);
        CHECK(svgbridge_load(D("wide.svg"), &s, err, 256) && s.width == 8192 && s.height == 410,
              "20000x1000 -> 8192x410 (got %dx%d)", s.width, s.height);
        svgbridge_free(&s); memset(&s, 0, sizeof s);
        CHECK(svgbridge_load(D("tall.svg"), &s, err, 256) && s.width == 205 && s.height == 8192,
              "500x20000 -> 205x8192 (got %dx%d)", s.width, s.height);
        svgbridge_free(&s); memset(&s, 0, sizeof s);
        CHECK(svgbridge_load(D("normal.svg"), &s, err, 256) && s.width == 300 && s.height == 150,
              "300x150 unchanged (got %dx%d)", s.width, s.height);
        svgbridge_free(&s); memset(&s, 0, sizeof s);
        CHECK(svgbridge_load(D("huge.svg"), &s, err, 256) && s.width == 8192 && s.height == 4096,
              "1e20 x 5e19 -> 8192x4096 (got %dx%d)", s.width, s.height);
        svgbridge_free(&s);
    }

    printf("[CRYPTO] metadata key\n");
    {
        char k[8], full[9];
        snprintf(full, sizeof full, "%08x", (unsigned)cm_name_hash("CryptoObject"));
        cm_type_key("CryptoObject", k);
        CHECK(strncmp(k, full, 7) == 0 && strlen(k) == 7, "key = first 7 hex of hash (%s -> %s)", full, k);
    }

    printf("[OUTPUT] folder / prefix resolution\n");
    {
        char out[1024], want[1024];
        /* Folder form joins with the platform separator (AP_PATH_SEP); both
           separators are still accepted when parsing, on either platform. A
           NULL dir means the prefix form, where 'stem' is the whole answer. */
        struct { const char *in, *scene, *dir, *stem, *what; } c[] = {
            { "data",              "C:\\proj\\Scenes\\Shot010.lws", "data",        "Shot010_",       "existing folder -> <folder>/<scene>_" },
            { "Z:\\no\\such\\",    "Shot010.lws",                   "Z:\\no\\such", "Shot010_",       "trailing slash = folder even if missing" },
            { "Z:\\renders/",      "a/b/Shot.v2.lws",               "Z:\\renders",  "Shot.v2_",       "mixed slashes, dotted name keeps all but extension" },
            { "data\\",            "",                              "data",        "render_",        "no scene name -> render_" },
            { "data",              "Untitled",                      "data",        "Untitled_",      "scene without extension" },
            { "data",              "bad|name?.lws",                 "data",        "bad_name__",     "unsafe filename chars replaced" },
            { "C:\\out\\shot_",    "Shot010.lws",                   NULL,          "C:\\out\\shot_", "prefix form unchanged (Render Pass Manager)" },
            { "C:\\out\\cm.EXR",   "Shot010.lws",                   NULL,          "C:\\out\\cm",    "prefix form still drops .exr" },
        };
        int i;
        for (i = 0; i < (int)(sizeof c / sizeof c[0]); ++i) {
            if (c[i].dir) snprintf(want, sizeof want, "%s%c%s", c[i].dir, AP_PATH_SEP, c[i].stem);
            else          snprintf(want, sizeof want, "%s", c[i].stem);
            ap_exr_resolve_base(c[i].in, c[i].scene, out, sizeof out);
            CHECK(strcmp(out, want) == 0, "%-48s '%s'", c[i].what, out);
        }
    }

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail;
}
